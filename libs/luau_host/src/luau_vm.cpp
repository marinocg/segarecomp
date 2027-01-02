// SEG-137-T002 (ADR 0294): the restricted per-mod Luau VM. See luau_host.hpp and docs/architecture/luau-trust-policy.md.
#include "segarecomp/luau_api.hpp"
#include "segarecomp/luau_host.hpp"

#include "segarecomp/sha256.hpp"

#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

// Native code generation is not built (third_party/luau/CMakeLists.txt); this makes the claim a compile-time fact for every translation unit that includes the VM.
static_assert(SEGARECOMP_LUAU_CODEGEN == 0, "Luau native code generation must not be built");

namespace segarecomp::luau {

using Clock = std::chrono::steady_clock;

const char *fault_name(Fault fault) {
  switch (fault) {
    case Fault::none: return "none";
    case Fault::error: return "error";
    case Fault::budget: return "budget";
    case Fault::memory: return "memory";
    case Fault::stack: return "stack";
    case Fault::watchdog: return "watchdog";
    case Fault::capability: return "capability";
    case Fault::range: return "range";
    case Fault::phase: return "phase";
    case Fault::state: return "state";
  }
  return "error";
}

Limits policy_limits() { return Limits{}; }


enum class Phase { none, load, reset, frame_begin, input, post_input, frame_end, render };

struct VmImpl {
  Limits limits;
  std::array<std::uint8_t, 32> identity{};
  std::string identity_hex;
  lua_State *main = nullptr, *env = nullptr;   // `env` is the mod's sandboxed thread (its own globals table)
  std::uint64_t used = 0;
  bool out_of_memory = false;
  bool chunk_loaded = false;   // a chunk was loaded into the mod environment before: imports may no longer be cached
  bool running = false;
  std::string platform = "genesis";   // ADR 0325: which names and capability rules the bindings follow
  Fault fault = Fault::none;
  std::string fault_message;
  bool nondeterministic = false;
  std::uint64_t callback_units = 0, frame_units = 0, frame = ~std::uint64_t{0};
  Clock::time_point callback_start, frame_start;
  double frame_ms = 0;
  std::uint64_t rng = 0;
  bool closed = false;
  std::uint64_t leaked = 0;
  // host API (luau_api.hpp); `granted` empty and `has_host` false = no `sega` table
  bool has_host = false;
  std::set<std::string> granted;
  Phase phase = Phase::none;
  const FrameInput *input = nullptr;   // valid only inside run_callback
  Output staged;                       // discarded unless the callback succeeds
  int overlay_target = 0;              // SEG-140-T004: the layer sega.overlay.rect/text draw into (0 = the fixed overlay)
};

namespace {

constexpr std::size_t kMaxMessage = 200;

VmImpl *impl_of(lua_State *L) { return static_cast<VmImpl *>(lua_callbacks(L)->userdata); }

void *allocator(void *ud, void *ptr, std::size_t osize, std::size_t nsize) {
  auto *im = static_cast<VmImpl *>(ud);
  const std::size_t old = ptr != nullptr ? osize : 0;
  if (nsize == 0) {
    if (ptr != nullptr) {
      im->used -= old;
      std::free(ptr);
    }
    return nullptr;
  }
  if (nsize > old && im->used - old + nsize > im->limits.memory_bytes) {   // a shrink always succeeds; growth is checked against the quota
    im->out_of_memory = true;
    return nullptr;
  }
  void *p = std::realloc(ptr, nsize);
  if (p == nullptr) return nullptr;
  im->used = im->used - old + nsize;
  return p;
}

void set_fault(VmImpl *im, Fault f, std::string message) {
  if (im->fault != Fault::none) return;
  im->fault = f;
  im->fault_message = std::move(message);
  // Both depend on host time: the watchdog directly, and a memory fault because the pinned collector paces itself by the clock, so near the quota the same run may or may not fault (trust policy).
  if (f == Fault::watchdog || f == Fault::memory) im->nondeterministic = true;
}

[[noreturn]] void raise(lua_State *L, const char *text) { luaL_error(L, "%s", text); }

// The deterministic budget. Called by the VM at every safepoint (function call, loop back-edge; gc >= 0 is a collector step and is not a budget unit). A fault is sticky: once one is set every later
// safepoint raises again, so a script cannot swallow the error with pcall and keep running.
void interrupt(lua_State *L, int gc) {
  if (gc >= 0) return;
  VmImpl *im = impl_of(L);
  if (im == nullptr || !im->running) return;
  if (im->fault != Fault::none) raise(L, "mod disabled");
  ++im->callback_units;
  ++im->frame_units;
  if (im->callback_units > im->limits.callback_units || im->frame_units > im->limits.frame_units) {
    set_fault(im, Fault::budget, "instruction budget exceeded");
    raise(L, "instruction budget exceeded");
  }
  if (static_cast<unsigned>(lua_stackdepth(L)) > im->limits.call_depth) {
    set_fault(im, Fault::stack, "call depth exceeded");
    raise(L, "call depth exceeded");
  }
  if ((im->callback_units & 255U) == 0) {   // watchdog: host-hang backstop, never part of the determinism guarantee
    const auto now = Clock::now();
    const double cb = std::chrono::duration<double, std::milli>(now - im->callback_start).count();
    const double fr = im->frame_ms + std::chrono::duration<double, std::milli>(now - im->frame_start).count();
    if ((im->limits.callback_watchdog_ms != 0 && cb > im->limits.callback_watchdog_ms) || (im->limits.frame_watchdog_ms != 0 && fr > im->limits.frame_watchdog_ms)) {
      set_fault(im, Fault::watchdog, "watchdog expired");
      raise(L, "watchdog expired");
    }
  }
}

// ---- deterministic math.random (policy section 3): splitmix64 seeded per callback ----
std::uint64_t next_random(VmImpl *im) {
  im->rng += 0x9E3779B97F4A7C15ULL;
  std::uint64_t z = im->rng;
  z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31U);
}

std::uint64_t seed_for(const std::array<std::uint8_t, 32> &identity, std::uint64_t frame, std::uint32_t index) {
  std::vector<std::uint8_t> in(identity.begin(), identity.end());
  for (unsigned i = 0; i < 8; ++i) in.push_back(static_cast<std::uint8_t>(frame >> (8U * i)));
  for (unsigned i = 0; i < 4; ++i) in.push_back(static_cast<std::uint8_t>(index >> (8U * i)));
  const std::string hex = sha256_hex(in);
  std::uint64_t seed = 0;
  for (unsigned i = 0; i < 8; ++i) {   // first 8 bytes of the digest, little endian
    const auto nib = [&](char c) { return static_cast<std::uint64_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    const std::uint64_t byte = nib(hex[2 * i]) * 16 + nib(hex[2 * i + 1]);
    seed |= byte << (8U * i);
  }
  return seed;
}

// An integer argument of math.random, range-checked so the result never depends on the host's out-of-range conversion.
int random_arg(lua_State *L, int n) {
  const double v = luaL_checknumber(L, n);
  if (!(v >= -2147483648.0 && v <= 2147483647.0) || v != std::floor(v)) luaL_argerror(L, n, "number has no integer representation");
  return static_cast<int>(v);
}

// tostring without host addresses: tables, functions, userdata, buffers and threads render as their type name (unless the user's own __tostring decides). The address fallback itself is removed from the
// pinned VM (third_party/luau/PIN.txt, luaL_tolstring), which is what every other conversion route relies on.
int safe_tostring(lua_State *L) {
  luaL_checkany(L, 1);
  switch (lua_type(L, 1)) {
    case LUA_TTABLE:
    case LUA_TUSERDATA:
      if (luaL_getmetafield(L, 1, "__tostring") != 0) {
        lua_pop(L, 1);
        luaL_tolstring(L, 1, nullptr);
        return 1;
      }
      [[fallthrough]];
    case LUA_TFUNCTION:
    case LUA_TLIGHTUSERDATA:
    case LUA_TTHREAD:
    case LUA_TBUFFER:
      lua_pushstring(L, luaL_typename(L, 1));
      return 1;
    default: luaL_tolstring(L, 1, nullptr); return 1;
  }
}

int math_random(lua_State *L) {
  VmImpl *im = impl_of(L);
  const double r = static_cast<double>(next_random(im) >> 11U) * (1.0 / 9007199254740992.0);   // [0, 1)
  switch (lua_gettop(L)) {
    case 0: lua_pushnumber(L, r); return 1;
    case 1: {
      const int hi = random_arg(L, 1);
      luaL_argcheck(L, 1 <= hi, 1, "interval is empty");
      lua_pushnumber(L, std::floor(r * hi) + 1);
      return 1;
    }
    case 2: {
      const int lo = random_arg(L, 1), hi = random_arg(L, 2);
      luaL_argcheck(L, lo <= hi, 2, "interval is empty");
      lua_pushnumber(L, std::floor(r * (static_cast<double>(hi) - lo + 1)) + lo);
      return 1;
    }
    default: luaL_error(L, "wrong number of arguments");
  }
  return 0;
}

int math_randomseed(lua_State *L) {
  luaL_error(L, "math.randomseed is not available");
  return 0;
}

// getmetatable for user tables only: the string metatable is not reachable (policy section 3).
int safe_getmetatable(lua_State *L) {
  luaL_checkany(L, 1);
  if (!lua_istable(L, 1)) {
    lua_pushnil(L);
    return 1;
  }
  if (luaL_getmetafield(L, 1, "__metatable") != 0) return 1;   // a protected metatable answers with its guard value, like the stock function
  if (lua_getmetatable(L, 1) == 0) lua_pushnil(L);
  return 1;
}

constexpr std::string_view kBaseAllowed[] = {"assert", "error", "ipairs", "next", "pairs", "pcall", "rawequal", "rawget", "rawset", "select",
                                             "setmetatable", "getmetatable", "tonumber", "tostring", "type", "typeof", "unpack"};
constexpr std::string_view kLibraries[] = {"math", "string", "table", "bit32", "utf8", "buffer"};

bool allowed_global(std::string_view name) {
  return std::find(std::begin(kBaseAllowed), std::end(kBaseAllowed), name) != std::end(kBaseAllowed) ||
         std::find(std::begin(kLibraries), std::end(kLibraries), name) != std::end(kLibraries);
}

void open_library(lua_State *L, lua_CFunction open, const char *name) {
  lua_pushcfunction(L, open, nullptr);
  lua_pushstring(L, name);
  lua_call(L, 1, 0);
}

// The environments are marked "safe", as upstream's own sandbox does: the VM may then run the compiler's FASTCALL builtins without reading the globals. That is sound only while (a) every
// builtin the host removed or replaced is in the compiler's disabled list (luau_compile.cpp), which the pinned compiler honors for every spelling since the local patch in
// third_party/luau/PIN.txt (`luau_adversarial_test` checks the list against the compiler's own table), and (b) the compiler is told every global any script of the mod assigns. Imports are
// cached only for a mod with one script (see Vm::load).
// The stock luaL_sandbox / luaL_sandboxthread live in linit.cpp, which also opens the disallowed libraries and is therefore not compiled (third_party/luau/CMakeLists.txt); these are their
// equivalents for the libraries this host opens: every library table, the string metatable and the globals table become read-only, and each mod's thread gets its own globals proxying the frozen ones.
void freeze_globals(lua_State *L) {
  lua_pushnil(L);
  while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
    if (lua_istable(L, -1)) lua_setreadonly(L, -1, true);
    lua_pop(L, 1);
  }
  lua_pushliteral(L, "");
  if (lua_getmetatable(L, -1) != 0) {
    lua_setreadonly(L, -1, true);
    lua_pop(L, 2);
  } else {
    lua_pop(L, 1);
  }
  lua_setreadonly(L, LUA_GLOBALSINDEX, true);
  lua_setsafeenv(L, LUA_GLOBALSINDEX, true);
}

void sandbox_thread(lua_State *L) {
  lua_newtable(L);
  lua_newtable(L);
  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_setfield(L, -2, "__index");
  lua_setreadonly(L, -1, true);
  lua_setmetatable(L, -2);
  lua_replace(L, LUA_GLOBALSINDEX);
  lua_setsafeenv(L, LUA_GLOBALSINDEX, true);
}

void install_host(lua_State *L, VmImpl *im);   // defined below with the bindings

// Builds the restricted globals on the main state: only the whitelisted libraries are opened, everything else the base library registered is removed, then the library tables are frozen.
void build_globals(lua_State *L, VmImpl *im) {
  open_library(L, luaopen_base, "");
  open_library(L, luaopen_math, LUA_MATHLIBNAME);
  open_library(L, luaopen_string, LUA_STRLIBNAME);
  open_library(L, luaopen_table, LUA_TABLIBNAME);
  open_library(L, luaopen_bit32, LUA_BITLIBNAME);
  open_library(L, luaopen_utf8, LUA_UTF8LIBNAME);
  open_library(L, luaopen_buffer, LUA_BUFFERLIBNAME);
  std::vector<std::string> remove;
  lua_pushnil(L);
  while (lua_next(L, LUA_GLOBALSINDEX) != 0) {
    lua_pop(L, 1);   // keep the key for lua_next
    if (lua_type(L, -1) == LUA_TSTRING && !allowed_global(lua_tostring(L, -1))) remove.emplace_back(lua_tostring(L, -1));
  }
  for (const std::string &name : remove) {
    lua_pushnil(L);
    lua_setfield(L, LUA_GLOBALSINDEX, name.c_str());
  }
  lua_pushcfunction(L, safe_tostring, "tostring");
  lua_setfield(L, LUA_GLOBALSINDEX, "tostring");
  lua_pushcfunction(L, safe_getmetatable, "getmetatable");
  lua_setfield(L, LUA_GLOBALSINDEX, "getmetatable");
  lua_getfield(L, LUA_GLOBALSINDEX, "math");
  lua_pushcfunction(L, math_random, "random");
  lua_setfield(L, -2, "random");
  lua_pushcfunction(L, math_randomseed, "randomseed");
  lua_setfield(L, -2, "randomseed");
  lua_pop(L, 1);
  if (im->has_host) install_host(L, im);
  freeze_globals(L);
}


// ---- the `sega` host API (luau_api.hpp, policy section 5) ----
// Every binding validates its own arguments and answers a violation with a sticky fault (range / phase / budget / capability): a script cannot catch it with pcall and continue.
[[noreturn]] void binding_fault(lua_State *L, Fault f, const std::string &message) {
  set_fault(impl_of(L), f, message);
  raise(L, message.c_str());
}

void require_phase(lua_State *L, Phase want, const char *name) {
  if (impl_of(L)->phase != want) binding_fault(L, Fault::phase, std::string(name) + " is not available in this phase");
}

void require_args(lua_State *L, int count, const char *name) {
  if (lua_gettop(L) != count) binding_fault(L, Fault::range, std::string(name) + " takes " + std::to_string(count) + " argument(s)");
}

// An integer argument in [lo, hi]: a non-number, NaN, infinity, fraction or out-of-range value is a range fault (never silently converted).
std::int64_t int_arg(lua_State *L, int n, std::int64_t lo, std::int64_t hi, const char *name) {
  if (lua_type(L, n) != LUA_TNUMBER) binding_fault(L, Fault::range, std::string("argument ") + std::to_string(n) + " of " + name + " must be a number");
  const double v = lua_tonumber(L, n);
  if (!std::isfinite(v) || v != std::floor(v) || v < static_cast<double>(lo) || v > static_cast<double>(hi))
    binding_fault(L, Fault::range, std::string("argument ") + std::to_string(n) + " of " + name + " is out of range");
  return static_cast<std::int64_t>(v);
}

std::string_view str_arg(lua_State *L, int n, const char *name) {
  if (lua_type(L, n) != LUA_TSTRING) binding_fault(L, Fault::range, std::string("argument ") + std::to_string(n) + " of " + name + " must be a string");
  std::size_t len = 0;
  const char *p = lua_tolstring(L, n, &len);
  return {p, len};
}

void note(VmImpl *im, const char *cause, std::string message) {
  if (im->staged.notes.size() < kNotesMax) im->staged.notes.push_back({cause, std::move(message)});
}

std::string printable(std::string_view text, std::size_t limit, bool &truncated) { return printable_ascii(text, limit, truncated); }

int sega_log(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_args(L, 1, "sega.log");
  const std::string_view text = str_arg(L, 1, "sega.log");
  if (im->staged.log.size() >= kLogLinesPerCallback) binding_fault(L, Fault::budget, "sega.log line limit exceeded");
  bool truncated = false;
  im->staged.log.push_back(printable(text, kLogLineBytes, truncated));
  if (truncated) note(im, "log_truncated", "a sega.log line was cut to 256 bytes");
  return 0;
}

// ---- guest memory and input (SEG-138-T001/T002): thin copies of the scheduler's services; the scheduler decides phase, range, alignment and budget ----
std::uint32_t space_id(std::string_view name, std::string_view platform) {   // SegaGenesisSpace / SegaSmsSpace / SegaCdSpace ids; 0 = unknown (the scheduler answers "space")
  if (platform == "master-system") return name == "z80.work_ram" ? 1U : name == "z80.cart_ram" ? 2U : 0U;
  if (platform == "sega-cd") return name == "main.work_ram" ? 1U : name == "main.word_ram" ? 2U : name == "sub.prg_ram" ? 3U : name == "gate.comm" ? 4U : 0U;
  if (platform == "saturn") return name == "sh2.high_ram" ? 1U : name == "sh2.low_ram" ? 2U : 0U;   // SegaSaturnSpace
  if (name == "m68k.work_ram") return 1;
  if (name == "m68k.rom") return 2;
  if (name == "z80.ram") return 3;
  if (name == "vdp.vram") return 4;
  if (name == "vdp.cram") return 5;
  if (name == "vdp.vsram") return 6;
  return 0;
}

const HostServices *services_of(lua_State *L, const char *name) {
  VmImpl *im = impl_of(L);
  if (im->input == nullptr || im->input->services == nullptr) binding_fault(L, Fault::phase, std::string(name) + " is not available in this phase");
  return im->input->services;
}

[[noreturn]] void service_fault(lua_State *L, int status, const char *name) {
  const Fault f = status == 1 ? Fault::capability : status == 8 ? Fault::phase : status == 7 ? Fault::budget : Fault::range;
  static const char *const kClass[] = {"ok", "capability", "space", "range", "alignment", "readonly", "owner", "budget", "phase", "audio-target", "audio-name"};
  binding_fault(L, f, std::string(name) + ": " + (status >= 0 && status <= 10 ? kClass[status] : "range") + " violation");
}

int sega_mem_read(lua_State *L) {
  // The documented phases of sega.mem.read (api table): NOT render. A native provider may read the render-phase frame copy (frame.work_ram); the Luau binding for it is sega.frame.value, so a
  // script that reaches for sega.mem.read in render (or load) is a deterministic phase fault no matter which capabilities it holds.
  const Phase now = impl_of(L)->phase;
  if (now != Phase::reset && now != Phase::frame_begin && now != Phase::input && now != Phase::post_input && now != Phase::frame_end) binding_fault(L, Fault::phase, "sega.mem.read is not available in this phase");
  const HostServices *sv = services_of(L, "sega.mem.read");
  require_args(L, 3, "sega.mem.read");
  const std::string_view space = str_arg(L, 1, "sega.mem.read");
  const std::int64_t offset = int_arg(L, 2, 0, 0xFFFFFFFFLL, "sega.mem.read"), width = int_arg(L, 3, 0, 255, "sega.mem.read");
  std::uint32_t value = 0;
  const int st = sv->read(sv->ctx, space_id(space, impl_of(L)->platform), static_cast<std::uint32_t>(offset), static_cast<std::uint32_t>(width), &value);
  if (st != 0) service_fault(L, st, "sega.mem.read");
  lua_pushnumber(L, static_cast<double>(value));
  return 1;
}

int sega_mem_write(lua_State *L) {
  const HostServices *sv = services_of(L, "sega.mem.write");
  require_args(L, 4, "sega.mem.write");
  const std::string_view space = str_arg(L, 1, "sega.mem.write");
  const std::int64_t offset = int_arg(L, 2, 0, 0xFFFFFFFFLL, "sega.mem.write"), width = int_arg(L, 3, 0, 255, "sega.mem.write"), value = int_arg(L, 4, 0, 0xFFFFFFFFLL, "sega.mem.write");
  const int st = sv->write(sv->ctx, space_id(space, impl_of(L)->platform), static_cast<std::uint32_t>(offset), static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(value));
  if (st != 0) service_fault(L, st, "sega.mem.write");
  return 0;
}

int sega_input_get(lua_State *L) {
  const HostServices *sv = services_of(L, "sega.input.get");
  require_args(L, 1, "sega.input.get");
  const std::int64_t port = int_arg(L, 1, 0, 255, "sega.input.get");
  std::uint32_t buttons = 0;
  const int st = sv->input_get(sv->ctx, static_cast<std::uint32_t>(port), &buttons);
  if (st != 0) service_fault(L, st, "sega.input.get");
  lua_pushnumber(L, static_cast<double>(buttons));
  return 1;
}

int sega_input_set(lua_State *L) {
  const HostServices *sv = services_of(L, "sega.input.set");
  require_args(L, 2, "sega.input.set");
  const std::int64_t port = int_arg(L, 1, 0, 255, "sega.input.set"), buttons = int_arg(L, 2, 0, 0xFFFFFFFFLL, "sega.input.set");
  const int st = sv->input_set(sv->ctx, static_cast<std::uint32_t>(port), static_cast<std::uint32_t>(buttons));
  if (st != 0) service_fault(L, st, "sega.input.set");
  return 0;
}

// SEG-145-T008: the audio bindings are thin copies of the scheduler's audio services (the SegaModAudioApi a native provider calls), so phase, capability, mapping and name rules are identical.
// A name that cannot be a declared token (empty, longer than 32, a NUL or non-printable byte) is passed as one no declaration can hold, so the scheduler answers "name" / "target" exactly as for C11.
std::string audio_token(std::string_view text) {
  const bool plausible = !text.empty() && text.size() <= 32 && std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x21 && c <= 0x7E; });
  return plausible ? std::string(text) : std::string(" ");
}

int audio_command(lua_State *L, int op, const char *name) {
  const HostServices *sv = services_of(L, name);
  require_args(L, op == 2 ? 0 : 1, name);
  const std::string token = op == 2 ? std::string("stop") : audio_token(str_arg(L, 1, name));
  const int st = sv->audio_command != nullptr ? sv->audio_command(sv->ctx, op, token.c_str()) : 1;
  if (st != 0) service_fault(L, st, name);
  return 0;
}
int sega_audio_play_sfx(lua_State *L) { return audio_command(L, 0, "sega.audio.play_sfx"); }
int sega_audio_play_music(lua_State *L) { return audio_command(L, 1, "sega.audio.play_music"); }
int sega_audio_stop_music(lua_State *L) { return audio_command(L, 2, "sega.audio.stop_music"); }

int sega_audio_event(lua_State *L) {
  const HostServices *sv = services_of(L, "sega.audio.event");
  require_args(L, 1, "sega.audio.event");
  const std::string token = audio_token(str_arg(L, 1, "sega.audio.event"));
  char out[33] = {};
  const int st = sv->audio_event != nullptr ? sv->audio_event(sv->ctx, token.c_str(), out) : 1;
  if (st != 0) service_fault(L, st, "sega.audio.event");
  if (out[0] == '\0') lua_pushnil(L);
  else lua_pushstring(L, out);
  return 1;
}

// ---- the Saturn's drawing list (ADR 0403): argument types here, every rule in the scheduler, so Luau and C11 refuse the same requests with the same cause ----
void drawing_call(lua_State *L, DrawingOp op, const std::int64_t *args, const char *text, DrawnSprite *sprite, const char *name) {
  const HostServices *sv = services_of(L, name);
  const int st = sv->drawing != nullptr ? sv->drawing(sv->ctx, op, args, text, sprite) : 1;
  if (st != 0) service_fault(L, st, name);
}
constexpr std::int64_t kInt32Lo = -2147483647LL - 1, kInt32Hi = 2147483647LL, kUint32Hi = 4294967295LL;
constexpr std::int64_t kSpriteIndexMax = 1 << 20;

// The number of a field, by name; a fault for a name there is not.
std::int64_t drawing_value(lua_State *L, const DrawnSprite &s, std::string_view field, const char *call) {
  if (field.size() == 2 && (field[0] == 'x' || field[0] == 'y') && field[1] >= '0' && field[1] <= '3') return field[0] == 'x' ? s.x[field[1] - '0'] : s.y[field[1] - '0'];
  if (field == "left") return *std::min_element(s.x, s.x + 4);
  if (field == "right") return *std::max_element(s.x, s.x + 4);
  if (field == "top") return *std::min_element(s.y, s.y + 4);
  if (field == "bottom") return *std::max_element(s.y, s.y + 4);
  if (field == "source") return s.source;
  if (field == "width") return s.width;
  if (field == "height") return s.height;
  if (field == "color") return s.color;
  if (field == "mode") return s.mode;
  if (field == "address") return s.address;
  if (field == "flags") return s.flags;
  binding_fault(L, Fault::range, std::string(call) + ": there is no such field");
}

int sega_drawing_count(lua_State *L) {
  require_args(L, 0, "sega.drawing.count");
  DrawnSprite s{};
  drawing_call(L, DrawingOp::count, nullptr, nullptr, &s, "sega.drawing.count");
  lua_pushnumber(L, s.flags);
  return 1;
}
int sega_drawing_get(lua_State *L) {
  require_args(L, 2, "sega.drawing.get");
  const std::int64_t index = int_arg(L, 1, 0, kSpriteIndexMax, "sega.drawing.get");
  DrawnSprite s{};
  drawing_call(L, DrawingOp::get, &index, nullptr, &s, "sega.drawing.get");
  const std::int64_t value = drawing_value(L, s, str_arg(L, 2, "sega.drawing.get"), "sega.drawing.get");
  lua_pushnumber(L, static_cast<double>(value));
  return 1;
}
int sega_drawing_find(lua_State *L) {
  constexpr const char *name = "sega.drawing.find";
  require_args(L, 4, name);
  const std::int64_t from = int_arg(L, 1, 0, kSpriteIndexMax, name), low = int_arg(L, 3, kInt32Lo, kUint32Hi, name), high = int_arg(L, 4, kInt32Lo, kUint32Hi, name);
  const std::string_view field = str_arg(L, 2, name);
  DrawnSprite s{};
  drawing_call(L, DrawingOp::count, nullptr, nullptr, &s, name);
  const std::int64_t count = s.flags;
  (void)drawing_value(L, DrawnSprite{}, field, name);   // a wrong name is a fault with an empty list too
  for (std::int64_t i = from; i < count; ++i) {
    drawing_call(L, DrawingOp::get, &i, nullptr, &s, name);
    const std::int64_t value = drawing_value(L, s, field, name);
    if (value >= low && value <= high) {
      lua_pushnumber(L, static_cast<double>(i));
      return 1;
    }
  }
  lua_pushnil(L);
  return 1;
}
int sega_drawing_hide(lua_State *L) {
  require_args(L, 1, "sega.drawing.hide");
  const std::int64_t index = int_arg(L, 1, 0, kSpriteIndexMax, "sega.drawing.hide");
  drawing_call(L, DrawingOp::hide, &index, nullptr, nullptr, "sega.drawing.hide");
  return 0;
}
int sega_drawing_move(lua_State *L) {
  constexpr const char *name = "sega.drawing.move";
  require_args(L, 3, name);
  const std::int64_t args[] = {int_arg(L, 1, 0, kSpriteIndexMax, name), int_arg(L, 2, kInt32Lo, kInt32Hi, name), int_arg(L, 3, kInt32Lo, kInt32Hi, name)};
  drawing_call(L, DrawingOp::move, args, nullptr, nullptr, name);
  return 0;
}
int sega_drawing_pin(lua_State *L) {
  constexpr const char *name = "sega.drawing.pin";
  require_args(L, 2, name);
  const std::string_view side = str_arg(L, 2, name);
  const std::int64_t args[] = {int_arg(L, 1, 0, kSpriteIndexMax, name), side == "none" ? 0 : side == "left" ? 1 : side == "right" ? 2 : 255};   // the scheduler refuses the last
  drawing_call(L, DrawingOp::pin, args, nullptr, nullptr, name);
  return 0;
}
int sega_drawing_image(lua_State *L) {
  constexpr const char *name = "sega.drawing.image";
  require_args(L, 2, name);
  const std::int64_t index = int_arg(L, 1, 0, kSpriteIndexMax, name);
  const std::string path(str_arg(L, 2, name));
  drawing_call(L, DrawingOp::image, &index, path.c_str(), nullptr, name);
  return 0;
}

// ---- the discs of the game (ADR 0433) ----
std::uint32_t disc_call(lua_State *L, DiscOp op, std::uint32_t number, const char *name) {
  const HostServices *sv = services_of(L, name);
  std::uint32_t out = 0;
  const int st = sv->disc != nullptr ? sv->disc(sv->ctx, op, number, &out) : 1;
  if (st != 0) service_fault(L, st, name);
  return out;
}
int sega_disc_number(lua_State *L) {
  require_args(L, 0, "sega.disc.number");
  lua_pushnumber(L, disc_call(L, DiscOp::number, 0, "sega.disc.number"));
  return 1;
}
int sega_disc_count(lua_State *L) {
  require_args(L, 0, "sega.disc.count");
  lua_pushnumber(L, disc_call(L, DiscOp::count, 0, "sega.disc.count"));
  return 1;
}
int sega_disc_change(lua_State *L) {
  constexpr const char *name = "sega.disc.change";
  require_args(L, 1, name);
  (void)disc_call(L, DiscOp::change, static_cast<std::uint32_t>(int_arg(L, 1, 0, 255, name)), name);
  return 0;
}

// ---- Master System presentation and render copies (ADR 0325): argument TYPES here, every value rule in the scheduler / compositor, so Luau and C11 refuse the same requests with the same cause ----
bool picture_overlay(lua_State *L) { return impl_of(L)->platform == "master-system"; }

void present_call(lua_State *L, PresentOp op, const std::int64_t *args, const std::uint8_t *bytes, std::uint32_t length, const char *name) {
  const HostServices *sv = services_of(L, name);
  const int st = sv->present != nullptr ? sv->present(sv->ctx, op, args, bytes, length) : 1;
  if (st != 0) service_fault(L, st, name);
}

template <std::size_t N>
int present_integers(lua_State *L, PresentOp op, const std::int64_t (&lo)[N], const std::int64_t (&hi)[N], const char *name) {
  require_phase(L, Phase::render, name);
  require_args(L, static_cast<int>(N), name);
  std::int64_t a[N];
  for (std::size_t i = 0; i < N; ++i) a[i] = int_arg(L, static_cast<int>(i) + 1, lo[i], hi[i], name);
  present_call(L, op, a, nullptr, 0, name);
  return 0;
}
int sega_present_color(lua_State *L) { return present_integers<2U>(L, PresentOp::color, {0, 0}, {kUint32Hi, kUint32Hi}, "sega.present.color"); }
int sega_present_scroll(lua_State *L) { return present_integers<2U>(L, PresentOp::scroll, {kInt32Lo, kInt32Lo}, {kInt32Hi, kInt32Hi}, "sega.present.scroll"); }
int sega_present_sprite(lua_State *L) {
  return present_integers<6U>(L, PresentOp::sprite, {kInt32Lo, kInt32Lo, 0, 0, 0, 0}, {kInt32Hi, kInt32Hi, kUint32Hi, kUint32Hi, kUint32Hi, kUint32Hi}, "sega.present.sprite");
}

// Exactly 2 * N hexadecimal digits -> N bytes.
void hex_bytes(lua_State *L, int n, std::uint8_t *out, std::size_t count, const char *name) {
  const std::string_view text = str_arg(L, n, name);
  const auto nibble = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  if (text.size() != count * 2) binding_fault(L, Fault::range, std::string(name) + " takes " + std::to_string(count * 2) + " hexadecimal digits");
  for (std::size_t i = 0; i < count; ++i) {
    const int hi = nibble(text[2 * i]), lo = nibble(text[2 * i + 1]);
    if (hi < 0 || lo < 0) binding_fault(L, Fault::range, std::string(name) + " takes hexadecimal digits");
    out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
  }
}
int sega_present_pattern(lua_State *L) {
  require_phase(L, Phase::render, "sega.present.pattern");
  require_args(L, 2, "sega.present.pattern");
  const std::int64_t index = int_arg(L, 1, 0, kUint32Hi, "sega.present.pattern");
  std::uint8_t rows[32];
  hex_bytes(L, 2, rows, sizeof rows, "sega.present.pattern");
  present_call(L, PresentOp::pattern, &index, rows, sizeof rows, "sega.present.pattern");
  return 0;
}
int sega_present_colors(lua_State *L) {
  require_phase(L, Phase::render, "sega.present.colors");
  require_args(L, 1, "sega.present.colors");
  std::uint8_t colours[16];
  hex_bytes(L, 1, colours, sizeof colours, "sega.present.colors");
  present_call(L, PresentOp::colors, nullptr, colours, sizeof colours, "sega.present.colors");
  return 0;
}
int sega_frame_work_ram(lua_State *L) {
  require_phase(L, Phase::render, "sega.frame.work_ram");
  require_args(L, 2, "sega.frame.work_ram");
  const HostServices *sv = services_of(L, "sega.frame.work_ram");
  const std::int64_t offset = int_arg(L, 1, 0, kUint32Hi, "sega.frame.work_ram"), width = int_arg(L, 2, 0, 255, "sega.frame.work_ram");
  std::uint32_t value = 0;
  const int st = sv->read(sv->ctx, 1U, static_cast<std::uint32_t>(offset), static_cast<std::uint32_t>(width), &value);
  if (st != 0) service_fault(L, st, "sega.frame.work_ram");
  lua_pushnumber(L, static_cast<double>(value));
  return 1;
}
int sega_frame_vdp_byte(lua_State *L) {
  static const char *const kName = "sega.frame.sms" "_vdp";
  require_phase(L, Phase::render, kName);
  require_args(L, 2, kName);
  const HostServices *sv = services_of(L, kName);
  const std::string_view region = str_arg(L, 1, kName);
  static const struct { std::string_view name; VdpRegion region; } kRegions[] = {{"vram", VdpRegion::vram},         {"cram", VdpRegion::cram},
                                                                                   {"register", VdpRegion::registers}, {"sprite_y", VdpRegion::sprite_y},
                                                                                   {"sprite_x", VdpRegion::sprite_x},  {"sprite_pattern", VdpRegion::sprite_pattern}};
  const std::int64_t index = int_arg(L, 2, 0, kUint32Hi, kName);
  for (const auto &r : kRegions) {
    if (r.name != region) continue;
    std::uint32_t value = 0;
    const int st = sv->vdp_byte != nullptr ? sv->vdp_byte(sv->ctx, r.region, static_cast<std::uint32_t>(index), &value) : 1;
    if (st != 0) service_fault(L, st, kName);
    lua_pushnumber(L, static_cast<double>(value));
    return 1;
  }
  binding_fault(L, Fault::range, std::string(kName) + ": unknown region");
}

int sega_frame_value(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.frame.value");
  require_args(L, 1, "sega.frame.value");
  const std::string_view name = str_arg(L, 1, "sega.frame.value");
  if (name.empty() || name.size() > kFrameValueNameBytes) binding_fault(L, Fault::range, "argument 1 of sega.frame.value is not a valid value name");
  if (im->input != nullptr)
    for (const FrameValue &v : im->input->values)
      if (v.name == name) {
        lua_pushnumber(L, static_cast<double>(v.value));
        return 1;
      }
  lua_pushnil(L);
  return 1;
}

// SEG-138-T011: the overlay rules live in luau_api.cpp (shared with the native ABI 2 render API); the bindings only convert arguments and map a refusal to the callback's fault.
void overlay_result(lua_State *L, const OverlayCall &r) {
  if (r.status != OverlayCall::Status::ok) binding_fault(L, r.status == OverlayCall::Status::budget ? Fault::budget : Fault::range, r.message);
}

int anchor_index(std::string_view name) {   // the viewer's SvOvAnchor order
  static constexpr std::array<std::string_view, 9> names = {"top_left", "top_center", "top_right", "middle_left", "center", "middle_right", "bottom_left", "bottom_center", "bottom_right"};
  for (std::size_t i = 0; i < names.size(); ++i)
    if (names[i] == name) return static_cast<int>(i);
  return -1;
}

int sega_overlay_layer(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.overlay.layer");
  require_args(L, 8, "sega.overlay.layer");
  OverlayLayerDecl d;
  d.index = static_cast<int>(int_arg(L, 1, 1, kOverlayLayersMax, "sega.overlay.layer"));
  const int anchor = anchor_index(str_arg(L, 2, "sega.overlay.layer"));
  if (anchor < 0) binding_fault(L, Fault::range, "argument 2 of sega.overlay.layer is not a known anchor");
  d.anchor = anchor;
  const std::string_view reference = str_arg(L, 3, "sega.overlay.layer");
  if (reference != "picture" && reference != "presentation") binding_fault(L, Fault::range, "argument 3 of sega.overlay.layer must be \"picture\" or \"presentation\"");
  d.reference = reference == "picture" ? 0 : 1;
  d.dx = static_cast<int>(int_arg(L, 4, -2048, 2048, "sega.overlay.layer"));
  d.dy = static_cast<int>(int_arg(L, 5, -2048, 2048, "sega.overlay.layer"));
  d.w = static_cast<int>(int_arg(L, 6, 1, kOverlayLayerSide, "sega.overlay.layer"));
  d.h = static_cast<int>(int_arg(L, 7, 1, kOverlayLayerSide, "sega.overlay.layer"));
  d.z = static_cast<int>(int_arg(L, 8, 0, kOverlayLayersMax - 1, "sega.overlay.layer"));
  overlay_result(L, overlay_declare_layer(im->staged, d));
  return 0;
}

int sega_overlay_target(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.overlay.target");
  require_args(L, 1, "sega.overlay.target");
  const std::int64_t index = int_arg(L, 1, 0, kOverlayLayersMax, "sega.overlay.target");
  overlay_result(L, overlay_select_target(im->staged, im->overlay_target, index));
  return 0;
}

int sega_overlay_rect(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.overlay.rect");
  require_args(L, 5, "sega.overlay.rect");
  constexpr std::int64_t kCoord = 1 << 20;
  const std::int64_t x = int_arg(L, 1, -kCoord, kCoord, "sega.overlay.rect"), y = int_arg(L, 2, -kCoord, kCoord, "sega.overlay.rect");
  const std::int64_t w = int_arg(L, 3, 0, kCoord, "sega.overlay.rect"), h = int_arg(L, 4, 0, kCoord, "sega.overlay.rect");
  const std::int64_t rgba = int_arg(L, 5, 0, 4294967295LL, "sega.overlay.rect");
  if (picture_overlay(L)) {   // ADR 0325: on this platform the overlay surface is the presented picture, drawn by the scheduler's compositor
    const std::int64_t a[5] = {x, y, w, h, rgba};
    present_call(L, PresentOp::rect, a, nullptr, 0, "sega.overlay.rect");
    return 0;
  }
  overlay_result(L, overlay_rect(im->staged, im->overlay_target, x, y, w, h, static_cast<std::uint32_t>(rgba)));
  return 0;
}

int sega_scene(lua_State *L) {   // SEG-139-T004: names the frame's scene; a malformed name is a script error (range), never repaired
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.scene");
  require_args(L, 1, "sega.scene");
  overlay_result(L, overlay_scene(im->staged, str_arg(L, 1, "sega.scene")));
  return 0;
}

// SEG-140-T008: the typed virtual-sprite submission; every rule is luau_api.cpp's (the host's whole-set validation decides what a command means).
int sega_sprite_space(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.space");
  require_args(L, 1, "sega.sprite.space");
  overlay_result(L, sprite_space(im->staged, str_arg(L, 1, "sega.sprite.space")));
  return 0;
}
int sega_sprite_budget(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.budget");
  require_args(L, 1, "sega.sprite.budget");
  overlay_result(L, sprite_budget(im->staged, str_arg(L, 1, "sega.sprite.budget")));
  return 0;
}
int sega_sprite_tile(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.tile");
  require_args(L, 2, "sega.sprite.tile");
  const std::int64_t index = int_arg(L, 1, -1, 1 << 20, "sega.sprite.tile");
  overlay_result(L, sprite_tile(im->staged, index, str_arg(L, 2, "sega.sprite.tile")));
  return 0;
}
int sega_sprite_palette(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.palette");
  require_args(L, 2, "sega.sprite.palette");
  const std::int64_t line = int_arg(L, 1, -1, 1 << 20, "sega.sprite.palette");
  overlay_result(L, sprite_palette(im->staged, line, str_arg(L, 2, "sega.sprite.palette")));
  return 0;
}
int sega_sprite_add(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.add");
  require_args(L, 9, "sega.sprite.add");
  const std::string_view provenance = str_arg(L, 1, "sega.sprite.add"), layer = str_arg(L, 2, "sega.sprite.add");
  constexpr std::int64_t kBig = 1 << 20;
  const std::int64_t x = int_arg(L, 3, -kBig, kBig, "sega.sprite.add"), y = int_arg(L, 4, -kBig, kBig, "sega.sprite.add"), w = int_arg(L, 5, -kBig, kBig, "sega.sprite.add"), h = int_arg(L, 6, -kBig, kBig, "sega.sprite.add");
  const std::int64_t tile = int_arg(L, 7, -kBig, kBig, "sega.sprite.add"), palette = int_arg(L, 8, -kBig, kBig, "sega.sprite.add"), flags = int_arg(L, 9, -kBig, kBig, "sega.sprite.add");
  overlay_result(L, sprite_add(im->staged, provenance, layer, x, y, w, h, tile, palette, flags));
  return 0;
}
int sega_sprite_clip(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.sprite.clip");
  require_args(L, 4, "sega.sprite.clip");
  constexpr std::int64_t kBig = 1 << 20;
  const std::int64_t x = int_arg(L, 1, -kBig, kBig, "sega.sprite.clip"), y = int_arg(L, 2, -kBig, kBig, "sega.sprite.clip"), w = int_arg(L, 3, -kBig, kBig, "sega.sprite.clip"), h = int_arg(L, 4, -kBig, kBig, "sega.sprite.clip");
  overlay_result(L, sprite_clip(im->staged, x, y, w, h));
  return 0;
}

int sega_overlay_text(lua_State *L) {
  VmImpl *im = impl_of(L);
  require_phase(L, Phase::render, "sega.overlay.text");
  require_args(L, 4, "sega.overlay.text");
  constexpr std::int64_t kCoord = 1 << 20;
  const std::int64_t x = int_arg(L, 1, -kCoord, kCoord, "sega.overlay.text"), y = int_arg(L, 2, -kCoord, kCoord, "sega.overlay.text");
  const std::string_view text = str_arg(L, 3, "sega.overlay.text");
  const std::int64_t rgba = int_arg(L, 4, 0, 4294967295LL, "sega.overlay.text");
  if (picture_overlay(L)) {
    const std::int64_t a[3] = {x, y, rgba};
    present_call(L, PresentOp::text, a, reinterpret_cast<const std::uint8_t *>(text.data()), static_cast<std::uint32_t>(std::min<std::size_t>(text.size(), 0xFFFF)), "sega.overlay.text");
    return 0;
  }
  overlay_result(L, overlay_text(im->staged, im->overlay_target, x, y, text, static_cast<std::uint32_t>(rgba)));
  return 0;
}

bool api_granted(const VmImpl &im, const ApiEntry &e) {
  const std::vector<std::string_view> any = api_capabilities(e, im.platform);
  return any.empty() || std::any_of(any.begin(), any.end(), [&](std::string_view c) { return im.granted.count(std::string(c)) != 0; });
}

// __index of every `sega` namespace table: a name that exists in the API list but whose capability was not declared is a capability fault the moment the script reaches for it (the binding is absent);
// any other missing key is plain nil. The upvalue is the namespace prefix.
int sega_missing(lua_State *L) {
  VmImpl *im = impl_of(L);
  const char *prefix = lua_tostring(L, lua_upvalueindex(1));
  if (lua_type(L, 2) == LUA_TSTRING && prefix != nullptr) {
    const ApiEntry *e = find_api(std::string(prefix) + "." + lua_tostring(L, 2));
    if (e != nullptr && api_on_platform(*e, im->platform) && !e->capability.empty() && !api_granted(*im, *e))
      binding_fault(L, Fault::capability, "capability not declared: " + std::string(api_capabilities(*e, im->platform).front()));
  }
  lua_pushnil(L);
  return 1;
}

void guard_namespace(lua_State *L, const char *prefix) {   // table on top of the stack
  lua_newtable(L);
  lua_pushstring(L, prefix);
  lua_pushcclosurek(L, sega_missing, "index", 1, nullptr);
  lua_setfield(L, -2, "__index");
  lua_pushliteral(L, "locked");
  lua_setfield(L, -2, "__metatable");
  lua_setreadonly(L, -1, true);
  lua_setmetatable(L, -2);
}

void bind(lua_State *L, VmImpl *im, std::string_view name, lua_CFunction fn) {   // `sega.<name>` leaf on the table on top of the stack, only when its capability is granted
  const ApiEntry *e = find_api(name);
  if (e == nullptr || !api_on_platform(*e, im->platform) || !api_granted(*im, *e)) return;
  const std::string leaf(name.substr(name.rfind('.') + 1));
  lua_pushcfunction(L, fn, leaf.c_str());
  lua_setfield(L, -2, leaf.c_str());
}

void install_host(lua_State *L, VmImpl *im) {
  lua_newtable(L);   // sega
  bind(L, im, "sega.log", sega_log);
  bind(L, im, "sega.scene", sega_scene);
  lua_newtable(L);   // sega.frame
  bind(L, im, "sega.frame.value", sega_frame_value);
  bind(L, im, "sega.frame.work_ram", sega_frame_work_ram);
  bind(L, im, "sega.frame.sms" "_vdp", sega_frame_vdp_byte);
  guard_namespace(L, "sega.frame");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "frame");
  lua_newtable(L);   // sega.mem
  bind(L, im, "sega.mem.read", sega_mem_read);
  bind(L, im, "sega.mem.write", sega_mem_write);
  guard_namespace(L, "sega.mem");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "mem");
  lua_newtable(L);   // sega.input
  bind(L, im, "sega.input.get", sega_input_get);
  bind(L, im, "sega.input.set", sega_input_set);
  guard_namespace(L, "sega.input");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "input");
  lua_newtable(L);   // sega.overlay
  bind(L, im, "sega.overlay.rect", sega_overlay_rect);
  bind(L, im, "sega.overlay.text", sega_overlay_text);
  bind(L, im, "sega.overlay.layer", sega_overlay_layer);
  bind(L, im, "sega.overlay.target", sega_overlay_target);
  if (im->granted.count("overlay.rgba") != 0) {
    lua_pushnumber(L, im->platform == "master-system" ? 256 : kOverlayWidth);   // the presented picture (ADR 0325)
    lua_setfield(L, -2, "width");
    lua_pushnumber(L, im->platform == "master-system" ? 224 : kOverlayHeight);
    lua_setfield(L, -2, "height");
  }
  guard_namespace(L, "sega.overlay");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "overlay");
  lua_newtable(L);   // sega.sprite (SEG-140-T008; the same overlay.rgba output capability: it grants no read access)
  bind(L, im, "sega.sprite.space", sega_sprite_space);
  bind(L, im, "sega.sprite.budget", sega_sprite_budget);
  bind(L, im, "sega.sprite.tile", sega_sprite_tile);
  bind(L, im, "sega.sprite.palette", sega_sprite_palette);
  bind(L, im, "sega.sprite.add", sega_sprite_add);
  bind(L, im, "sega.sprite.clip", sega_sprite_clip);
  guard_namespace(L, "sega.sprite");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "sprite");
  if (im->platform == "master-system") {
    lua_newtable(L);   // sega.present (ADR 0325)
    bind(L, im, "sega.present.color", sega_present_color);
    bind(L, im, "sega.present.scroll", sega_present_scroll);
    bind(L, im, "sega.present.pattern", sega_present_pattern);
    bind(L, im, "sega.present.colors", sega_present_colors);
    bind(L, im, "sega.present.sprite", sega_present_sprite);
    guard_namespace(L, "sega.present");
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "present");
  }
  if (im->platform == "saturn") {
    lua_newtable(L);   // sega.drawing (ADR 0403)
    bind(L, im, "sega.drawing.count", sega_drawing_count);
    bind(L, im, "sega.drawing.get", sega_drawing_get);
    bind(L, im, "sega.drawing.find", sega_drawing_find);
    bind(L, im, "sega.drawing.hide", sega_drawing_hide);
    bind(L, im, "sega.drawing.move", sega_drawing_move);
    bind(L, im, "sega.drawing.pin", sega_drawing_pin);
    bind(L, im, "sega.drawing.image", sega_drawing_image);
    guard_namespace(L, "sega.drawing");
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "drawing");
    lua_newtable(L);   // sega.disc (ADR 0433)
    bind(L, im, "sega.disc.number", sega_disc_number);
    bind(L, im, "sega.disc.count", sega_disc_count);
    bind(L, im, "sega.disc.change", sega_disc_change);
    guard_namespace(L, "sega.disc");
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "disc");
  }
  lua_newtable(L);   // sega.audio (SEG-145-T008)
  bind(L, im, "sega.audio.play_sfx", sega_audio_play_sfx);
  bind(L, im, "sega.audio.play_music", sega_audio_play_music);
  bind(L, im, "sega.audio.stop_music", sega_audio_stop_music);
  bind(L, im, "sega.audio.event", sega_audio_event);
  guard_namespace(L, "sega.audio");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, -2, "audio");
  guard_namespace(L, "sega");
  lua_setreadonly(L, -1, true);
  lua_setfield(L, LUA_GLOBALSINDEX, "sega");
}

// ---- mod state: canonical serialization of the one value save() returns (phases section 6.2) ----
// bytes: 1 false | 2 true | 3 number (f64 LE) | 4 string (u32 LE length, bytes) | 5 table (u32 LE entries, then key/value pairs; keys are numbers ascending, then strings bytewise ascending)
struct StateKey {
  bool is_number = false;
  double number = 0;
  std::string text;
  std::vector<std::uint8_t> value;   // serialized value
  bool operator<(const StateKey &o) const {
    if (is_number != o.is_number) return is_number;
    return is_number ? number < o.number : text < o.text;
  }
};

void put_u32(std::vector<std::uint8_t> &out, std::uint32_t v) {
  for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8U * i)));
}
void put_number(std::vector<std::uint8_t> &out, double v) {
  std::uint64_t bits = 0;
  std::memcpy(&bits, &v, sizeof bits);
  for (unsigned i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(bits >> (8U * i)));
}
void put_key(std::vector<std::uint8_t> &out, const StateKey &k) {
  if (k.is_number) {
    out.push_back(3);
    put_number(out, k.number);
  } else {
    out.push_back(4);
    put_u32(out, static_cast<std::uint32_t>(k.text.size()));
    out.insert(out.end(), k.text.begin(), k.text.end());
  }
}

bool serialize_value(lua_State *L, int index, unsigned depth, std::vector<std::uint8_t> &out, std::string &error) {
  index = lua_absindex(L, index);
  if (out.size() > kStateBytesMax) {
    error = "state exceeds the size limit";
    return false;
  }
  switch (lua_type(L, index)) {
    case LUA_TBOOLEAN: out.push_back(lua_toboolean(L, index) != 0 ? 2 : 1); return true;
    case LUA_TNUMBER: {
      const double v = lua_tonumber(L, index);
      if (!std::isfinite(v)) {
        error = "state contains a number that is not finite";
        return false;
      }
      out.push_back(3);
      put_number(out, v);
      return true;
    }
    case LUA_TSTRING: {
      std::size_t len = 0;
      const char *p = lua_tolstring(L, index, &len);
      if (len > kStateBytesMax) {
        error = "state exceeds the size limit";
        return false;
      }
      out.push_back(4);
      put_u32(out, static_cast<std::uint32_t>(len));
      out.insert(out.end(), p, p + len);
      return true;
    }
    case LUA_TTABLE: {
      if (depth >= kStateDepthMax) {
        error = "state is nested too deeply (or cyclic)";
        return false;
      }
      std::vector<StateKey> entries;
      std::size_t pending = 0;
      lua_pushnil(L);
      while (lua_next(L, index) != 0) {
        StateKey k;
        const int kt = lua_type(L, -2);
        if (kt == LUA_TNUMBER) {
          k.is_number = true;
          k.number = lua_tonumber(L, -2);
          if (!std::isfinite(k.number)) {
            error = "state contains a key that is not finite";
            return false;
          }
        } else if (kt == LUA_TSTRING) {
          std::size_t klen = 0;
          const char *kp = lua_tolstring(L, -2, &klen);   // length-aware: a key may contain NUL bytes
          k.text.assign(kp, klen);
        } else {
          error = "state contains a key that is neither a number nor a string";
          return false;
        }
        if (!serialize_value(L, -1, depth + 1, k.value, error)) return false;
        pending += k.value.size() + k.text.size() + 9;
        if (pending > kStateBytesMax) {
          error = "state exceeds the size limit";
          return false;
        }
        entries.push_back(std::move(k));
        lua_pop(L, 1);
      }
      std::sort(entries.begin(), entries.end());
      out.push_back(5);
      put_u32(out, static_cast<std::uint32_t>(entries.size()));
      for (const StateKey &k : entries) {
        put_key(out, k);
        out.insert(out.end(), k.value.begin(), k.value.end());
      }
      return true;
    }
    default: error = std::string("state contains a ") + luaL_typename(L, index); return false;
  }
}

struct StateReader {
  std::span<const std::uint8_t> data;
  std::size_t pos = 0;
  std::string error;
  bool fail(const char *why) {
    if (error.empty()) error = why;
    return false;
  }
  bool u8(std::uint8_t &v) {
    if (pos >= data.size()) return fail("state is truncated");
    v = data[pos++];
    return true;
  }
  bool u32(std::uint32_t &v) {
    if (data.size() - pos < 4) return fail("state is truncated");
    v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(data[pos + i]) << (8U * i);
    pos += 4;
    return true;
  }
  bool f64(double &v) {
    if (data.size() - pos < 8) return fail("state is truncated");
    std::uint64_t bits = 0;
    for (unsigned i = 0; i < 8; ++i) bits |= static_cast<std::uint64_t>(data[pos + i]) << (8U * i);
    pos += 8;
    std::memcpy(&v, &bits, sizeof v);
    if (!std::isfinite(v)) return fail("state contains a number that is not finite");
    return true;
  }
  bool str(std::string &s) {
    std::uint32_t len = 0;
    if (!u32(len)) return false;
    if (len > data.size() - pos) return fail("state is truncated");
    s.assign(reinterpret_cast<const char *>(data.data() + pos), len);
    pos += len;
    return true;
  }
};

// Parses one value and pushes it. Keys must be strictly increasing in the canonical order, which also rejects duplicates and makes the encoding unique.
bool deserialize_value(lua_State *L, StateReader &in, unsigned depth) {
  std::uint8_t tag = 0;
  if (!in.u8(tag)) return false;
  switch (tag) {
    case 1: lua_pushboolean(L, 0); return true;
    case 2: lua_pushboolean(L, 1); return true;
    case 3: {
      double v = 0;
      if (!in.f64(v)) return false;
      lua_pushnumber(L, v);
      return true;
    }
    case 4: {
      std::string s;
      if (!in.str(s)) return false;
      lua_pushlstring(L, s.data(), s.size());
      return true;
    }
    case 5: {
      if (depth >= kStateDepthMax) return in.fail("state is nested too deeply");
      std::uint32_t count = 0;
      if (!in.u32(count)) return false;
      if (count > (in.data.size() - in.pos) / 2U) return in.fail("state is truncated");
      lua_createtable(L, 0, static_cast<int>(std::min<std::uint32_t>(count, 64U)));
      StateKey previous;
      for (std::uint32_t i = 0; i < count; ++i) {
        StateKey k;
        std::uint8_t kt = 0;
        if (!in.u8(kt)) return false;
        if (kt == 3) {
          k.is_number = true;
          if (!in.f64(k.number)) return false;
        } else if (kt == 4) {
          if (!in.str(k.text)) return false;
        } else {
          return in.fail("state contains a key that is neither a number nor a string");
        }
        if (i > 0 && !(previous < k)) return in.fail("state keys are not in canonical order");
        if (!lua_checkstack(L, 4)) return in.fail("state is too large");
        if (k.is_number) lua_pushnumber(L, k.number);
        else lua_pushlstring(L, k.text.data(), k.text.size());
        if (!deserialize_value(L, in, depth + 1)) return false;
        lua_settable(L, -3);
        previous = std::move(k);
      }
      return true;
    }
    default: return in.fail("state contains an unknown value tag");
  }
}

CallResult state_fault(VmImpl *im, const std::string &message) {
  set_fault(im, Fault::state, message);
  if (im->out_of_memory) im->nondeterministic = true;   // a restore or save that hit the quota depends on host timing like any memory fault
  return {false, im->fault, im->fault_message, 0};
}

// Called after the protected call has returned, so it must not allocate inside the VM: converting a number error object (`error(1.5, 0)`) with lua_tostring does, and at the edge of the quota that
// allocation failed with nothing to catch it and ended the process (independent validation of 03f9d789, P1). Only an error object that already IS a string is read through the VM.
std::string bounded_message(lua_State *L) {
  std::string s = "error";
  if (lua_type(L, -1) == LUA_TSTRING) {
    std::size_t length = 0;
    const char *m = lua_tolstring(L, -1, &length);
    if (m != nullptr) s = m;
  } else if (lua_type(L, -1) == LUA_TNUMBER) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.14g", lua_tonumber(L, -1));
    s = buffer;
  }
  const std::size_t nl = s.find('\n');
  if (nl != std::string::npos) s.resize(nl);
  if (s.size() > kMaxMessage) s.resize(kMaxMessage);
  return s;
}

// Runs the function on top of `T` (already pushed) under the budget; classifies the outcome.
CallResult run(VmImpl *im, std::uint64_t frame, std::uint32_t index, int nargs = 0, Phase phase = Phase::none, int nresults = 0) {
  CallResult r;
  im->phase = phase;
  im->staged = Output{};
  im->overlay_target = 0;
  const auto now = Clock::now();
  if (im->frame != frame) {
    im->frame = frame;
    im->frame_units = 0;
    im->frame_ms = 0;
  }
  im->frame_start = now;
  im->callback_units = 0;
  im->callback_start = now;
  im->rng = seed_for(im->identity, frame, index);
  const std::uint64_t units_before = im->frame_units;
  im->running = true;
  const int status = lua_pcall(im->env, nargs, nresults, 0);
  im->running = false;
  im->phase = Phase::none;
  im->frame_ms += std::chrono::duration<double, std::milli>(Clock::now() - im->frame_start).count();
  r.units = im->frame_units - units_before;
  if (im->out_of_memory) set_fault(im, Fault::memory, "memory quota exceeded");
  if (status != 0) {
    const std::string message = bounded_message(im->env);
    lua_pop(im->env, 1);
    set_fault(im, Fault::error, message);
  }
  r.ok = im->fault == Fault::none;
  r.fault = im->fault;
  r.message = im->fault_message;
  return r;
}

}  // namespace

Vm::Vm(std::unique_ptr<VmImpl> impl) : impl_(std::move(impl)) {}

Vm::~Vm() { (void)close(); }

std::unique_ptr<Vm> Vm::create(std::string_view package_identity, const Limits &limits) { return create_vm(package_identity, limits, nullptr); }

std::unique_ptr<Vm> Vm::create(std::string_view package_identity, const Limits &limits, const HostConfig &host) { return create_vm(package_identity, limits, &host); }

std::unique_ptr<Vm> Vm::create_vm(std::string_view package_identity, const Limits &limits, const HostConfig *host) {
  if (package_identity.size() != 64) return nullptr;
  auto im = std::make_unique<VmImpl>();
  im->limits = limits;
  if (host != nullptr) {
    im->has_host = true;
    im->granted.insert(host->capabilities.begin(), host->capabilities.end());
    im->platform = host->platform;
  }
  im->identity_hex = std::string(package_identity);
  for (std::size_t i = 0; i < 32; ++i) {
    const auto nib = [&](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    const int hi = nib(package_identity[2 * i]), lo = nib(package_identity[2 * i + 1]);
    if (hi < 0 || lo < 0) return nullptr;
    im->identity[i] = static_cast<std::uint8_t>(hi * 16 + lo);
  }
  im->main = lua_newstate(allocator, im.get());
  if (im->main == nullptr) return nullptr;
  lua_callbacks(im->main)->userdata = im.get();
  lua_callbacks(im->main)->interrupt = interrupt;
  try {
    build_globals(im->main, im.get());
    im->env = lua_newthread(im->main);   // anchored on the main stack for the life of the VM
    sandbox_thread(im->env);
  } catch (...) {   // quota too small to even open the libraries
    lua_close(im->main);
    return nullptr;
  }
  return std::unique_ptr<Vm>(new Vm(std::move(im)));
}

CallResult Vm::load(const CompiledMod &compiled) {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed) return {false, Fault::error, "the VM is closed", 0};
  if (im->fault != Fault::none) return {false, im->fault, im->fault_message, 0};
  if (compiled.empty()) return {false, Fault::error, "no compiled scripts", 0};
  if (compiled.package_identity() != im->identity_hex) return {false, Fault::error, "the compiled scripts belong to another package identity", 0};   // refused, not a fault of this mod
  CallResult last;
  last.ok = true;
  for (const CompiledScript &s : compiled.scripts()) {
    const std::string chunk = "=" + s.path;
    // Cached imports (luau_load reads each imported global NOW and later uses see that value) are sound only for upstream's own case: ONE chunk, loaded once into a fresh environment, where only
    // the frozen globals exist at load time and the compiler does not import what the chunk assigns. The scripts of a larger mod share this environment and change it (upstream's linit.cpp
    // says safeenv must be false when a thread loads code twice), so for them the environment is unsafe during the load: every GETIMPORT is then a live lookup, and no script `__index` runs
    // outside the instruction budget. FASTCALL tests the flag when it runs, so it stays fast either way.
    const bool cache_imports = compiled.scripts().size() == 1 && !im->chunk_loaded;
    im->chunk_loaded = true;
    lua_setsafeenv(im->env, LUA_GLOBALSINDEX, cache_imports);
    const int status = luau_load(im->env, chunk.c_str(), reinterpret_cast<const char *>(s.bytecode.data()), s.bytecode.size(), 0);
    lua_setsafeenv(im->env, LUA_GLOBALSINDEX, true);
    if (status != 0) {
      const std::string message = bounded_message(im->env);
      lua_pop(im->env, 1);
      if (im->out_of_memory) set_fault(im, Fault::memory, "memory quota exceeded");
      else set_fault(im, Fault::error, message);
      return {false, im->fault, im->fault_message, 0};
    }
    last = run(im, 0, 0xFFFFFFFFU, 0, Phase::load);
    if (!last.ok) return last;
  }
  return last;
}

CallResult Vm::call(std::string_view name, std::uint64_t frame, std::uint32_t callback_index) {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed) return {false, Fault::error, "the VM is closed", 0};
  if (im->fault != Fault::none) return {false, im->fault, im->fault_message, 0};
  const std::string key(name);
  try {
    lua_getglobal(im->env, key.c_str());   // interns the name: may allocate, so it may hit the quota outside any protected call
  } catch (...) {
    set_fault(im, Fault::memory, "memory quota exceeded");
    return {false, Fault::memory, im->fault_message, 0};
  }
  if (lua_type(im->env, -1) != LUA_TFUNCTION) {
    lua_pop(im->env, 1);
    set_fault(im, Fault::error, "the callback is not a function");
    return {false, Fault::error, im->fault_message, 0};
  }
  return run(im, frame, callback_index);
}

namespace {
struct LifecycleCallback {
  std::string_view name;
  Phase phase;
  bool takes_frame;
};
constexpr LifecycleCallback kLifecycle[] = {
    {"reset", Phase::reset, false},       {"frame_begin", Phase::frame_begin, true}, {"input", Phase::input, true},
    {"post_input", Phase::post_input, true}, {"frame_end", Phase::frame_end, true}, {"render", Phase::render, true},
};
const LifecycleCallback *find_lifecycle(std::string_view name) {
  for (const LifecycleCallback &c : kLifecycle)
    if (c.name == name) return &c;
  return nullptr;
}
}  // namespace

bool Vm::defines(std::string_view name) {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed || !im->has_host || im->fault != Fault::none || find_lifecycle(name) == nullptr) return false;
  const std::string key(name);
  bool function = false;
  try {
    lua_getglobal(im->env, key.c_str());
    function = lua_type(im->env, -1) == LUA_TFUNCTION;
    lua_pop(im->env, 1);
  } catch (...) {
    set_fault(im, Fault::memory, "memory quota exceeded");
  }
  return function;
}

CallResult Vm::run_callback(std::string_view name, const FrameInput &input, std::uint32_t callback_index, Output &out) {
  VmImpl *im = impl_.get();
  out = Output{};
  if (im == nullptr || im->closed || !im->has_host) return {false, Fault::error, "the VM has no host API", 0};
  if (im->fault != Fault::none) return {false, im->fault, im->fault_message, 0};
  const LifecycleCallback *cb = find_lifecycle(name);
  if (cb == nullptr) return {false, Fault::error, "unknown lifecycle callback", 0};
  const std::string key(name);
  try {
    lua_getglobal(im->env, key.c_str());
  } catch (...) {
    set_fault(im, Fault::memory, "memory quota exceeded");
    return {false, Fault::memory, im->fault_message, 0};
  }
  if (lua_type(im->env, -1) != LUA_TFUNCTION) {   // an undefined callback is skipped
    lua_pop(im->env, 1);
    CallResult skipped;
    skipped.ok = true;
    return skipped;
  }
  if (cb->takes_frame) lua_pushnumber(im->env, static_cast<double>(input.number));
  im->input = &input;
  CallResult r = run(im, cb->takes_frame ? input.number : 0, callback_index, cb->takes_frame ? 1 : 0, cb->phase);
  im->input = nullptr;
  if (r.ok) out = std::move(im->staged);
  im->staged = Output{};
  im->overlay_target = 0;
  return r;
}

StateResult Vm::save_state() {
  VmImpl *im = impl_.get();
  StateResult r;
  if (im == nullptr || im->closed) {
    r.fault = Fault::error;
    r.message = "the VM is closed";
    return r;
  }
  if (im->fault != Fault::none) {
    r.fault = im->fault;
    r.message = im->fault_message;
    return r;
  }
  try {
    lua_getglobal(im->env, "save");
  } catch (...) {
    r.fault = Fault::memory;
    set_fault(im, Fault::memory, "memory quota exceeded");
    r.message = im->fault_message;
    return r;
  }
  if (lua_type(im->env, -1) != LUA_TFUNCTION) {   // no save(): the mod has no state
    lua_pop(im->env, 1);
    r.ok = true;
    return r;
  }
  const CallResult c = run(im, im->frame, 2, 0, Phase::none, 1);
  if (!c.ok) {
    r.fault = c.fault;
    r.message = c.message;
    return r;
  }
  std::string error;
  std::vector<std::uint8_t> blob;
  bool serialized = false;
  try {   // serialization runs outside any protected call: whatever the VM allocates or raises under it must be caught here
    serialized = lua_type(im->env, -1) != LUA_TNIL ? serialize_value(im->env, -1, 0, blob, error) : (error = "save() returned nil", false);
    lua_settop(im->env, 0);
  } catch (...) {
    set_fault(im, Fault::memory, "memory quota exceeded");
    r.fault = Fault::memory;
    r.message = im->fault_message;
    return r;
  }
  if (!serialized || blob.size() > kStateBytesMax) {
    set_fault(im, Fault::state, serialized ? "state exceeds the size limit" : error);
    r.fault = Fault::state;
    r.message = im->fault_message;
    return r;
  }
  r.ok = true;
  r.blob = std::move(blob);
  return r;
}

CallResult Vm::load_state(std::span<const std::uint8_t> blob) {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed) return {false, Fault::error, "the VM is closed", 0};
  if (im->fault != Fault::none) return {false, im->fault, im->fault_message, 0};
  if (blob.empty()) return {true, Fault::none, "", 0};
  if (blob.size() > kStateBytesMax) return state_fault(im, "state exceeds the size limit");
  try {
    lua_getglobal(im->env, "load");
    if (lua_type(im->env, -1) != LUA_TFUNCTION) {
      lua_pop(im->env, 1);
      return state_fault(im, "the mod has no load() for the saved state");
    }
    StateReader in;
    in.data = blob;
    if (!lua_checkstack(im->env, 16) || !deserialize_value(im->env, in, 0) || in.pos != blob.size()) {
      lua_settop(im->env, 0);
      return state_fault(im, in.error.empty() ? "state has trailing bytes" : in.error);
    }
  } catch (...) {
    return state_fault(im, "memory quota exceeded");
  }
  return run(im, im->frame, 3, 1, Phase::none);
}

bool Vm::disabled() const { return impl_ == nullptr || impl_->closed || impl_->fault != Fault::none; }
Fault Vm::fault() const { return impl_ != nullptr ? impl_->fault : Fault::none; }
bool Vm::nondeterministic() const { return impl_ != nullptr && impl_->nondeterministic; }
std::uint64_t Vm::memory_in_use() const { return impl_ != nullptr ? impl_->used : 0; }

std::string Vm::describe_global(std::string_view name) const {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed) return "closed";
  const std::string key(name);
  try {
    lua_getglobal(im->env, key.c_str());
  } catch (...) {
    return "memory";
  }
  std::string out;
  switch (lua_type(im->env, -1)) {
    case LUA_TNIL: out = "nil"; break;
    case LUA_TBOOLEAN: out = lua_toboolean(im->env, -1) != 0 ? "boolean:true" : "boolean:false"; break;
    case LUA_TNUMBER: {
      char buf[64];
      std::snprintf(buf, sizeof buf, "number:%.17g", lua_tonumber(im->env, -1));
      out = buf;
      break;
    }
    case LUA_TSTRING: out = std::string("string:") + lua_tostring(im->env, -1); break;
    default: out = lua_typename(im->env, lua_type(im->env, -1)); break;
  }
  lua_pop(im->env, 1);
  return out;
}

std::uint64_t Vm::close() {
  VmImpl *im = impl_.get();
  if (im == nullptr || im->closed) return im != nullptr ? im->leaked : 0;
  im->closed = true;
  im->running = false;
  lua_close(im->main);
  im->main = im->env = nullptr;
  im->leaked = im->used;
  return im->leaked;
}

}  // namespace segarecomp::luau
