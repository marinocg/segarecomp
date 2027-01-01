// SEG-138-T011 (ADR 0305): the same file serves a NATIVE ABI 2 provider (-DSEGARECOMP_MOD_NATIVE: no Luau VM; the provider is the package's compiled C11 source, wrapped so its render output is committed only
// when the callback did not fault) and, with -DSEGARECOMP_MOD_VIEWER, the played SDL3 program (SEG-138-T010) -- one scheduler adapter for every route, never a second lifecycle.
//
// SEG-138-T009 (ADR 0300): the scheduled-mod seam of a HEADLESS generated-native program. `segarecomp build --luau-package` (without a viewer) links this file, the Luau VM, the ONE mod scheduler
// (mod_scheduler.c) and a constant artifact (luau_artifact.c: compiled scripts, identity, granted capabilities, the declared memory ranges of the exact source revision) into the program. The headless
// frame capture (frame_capture.c, built with -DSEGARECOMP_CAPTURE_MOD) calls begin/checkpoint/end around its own run loop, so `mod diff-run` and `mod test` observe the SAME guest execution the
// scheduler drives: frame hashes, work-RAM region samples, and one MOD_SUMMARY line (fault state, replay witness, overlay digest).
//
// Nothing here reaches outside the scheduler: every guest access is a scheduler service checked against the declared ranges; a fault disables only the mod and the guest carries on. Strict determinism:
// no clock, no host RNG. The optional SEGARECOMP_MOD_CHECKPOINT=<frame> performs a save/restore round trip (capture, restore into the same machine, capture again) at the first slice boundary at or
// after that guest frame; the run then continues, so equal final digests with and without it prove the restore lost nothing.
#include "segarecomp/luau_api.hpp"
#include "segarecomp/sha256.hpp"
#include "sv_players_record.hpp"  // ADR 0420: render.players
#include "sv_canvas_record.hpp"   // ADR 0419: render.canvas
#include "mod_render_adapter.hpp"   // SEG-148-T015: the render-output adapter shared with the Sega CD mod host (render API, staging, the compatibility table)
// SEG-141-T003 (ADR 0327): a program with several mods (SEGARECOMP_MOD_SET) links both provider kinds; a single-mod program links exactly the one it carries.
#if defined(SEGARECOMP_MOD_NATIVE) || defined(SEGARECOMP_MOD_SET)
#define SEGARECOMP_MOD_HAS_NATIVE 1
#endif
#if !defined(SEGARECOMP_MOD_NATIVE) || defined(SEGARECOMP_MOD_SET)
#define SEGARECOMP_MOD_HAS_LUAU 1
#include "segarecomp/luau_phase_provider.hpp"
#endif


extern "C" {
#include "frame_capture.h"
#include "genesis_snapshot.h"
#include "mod_scheduler.h"
#include "runtime.h"
#include "mod_set_artifact.h"
}

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

extern "C" {
#ifndef SEGARECOMP_MOD_SET
#ifdef SEGARECOMP_MOD_NATIVE
extern const char segarecomp_mod_identity[];             // package identity (64 hex)
extern const char segarecomp_mod_capabilities[];         // comma separated catalogue names the build granted
extern const char segarecomp_mod_id[];
extern const unsigned long long segarecomp_mod_caps_required[2], segarecomp_mod_caps_optional[2];   // bitsets by capability id
const SegaModProvider *segarecomp_mod_provider(void **state_out);                                    // the package's ABI 2 entry symbol
#else
extern const unsigned char segarecomp_luau_artifact[];
extern const unsigned long segarecomp_luau_artifact_size;
extern const char segarecomp_luau_identity[];
extern const char segarecomp_luau_bytecode_digest[];
extern const char segarecomp_luau_capabilities[];
extern const unsigned long segarecomp_luau_memory_bytes, segarecomp_luau_budget_units;
extern const char segarecomp_luau_mod_id[];
#endif
// The scheduled-path constants (written by the build next to the artifact).
extern const unsigned long segarecomp_mod_state_schema;
extern const unsigned long segarecomp_mod_range_count;
extern const unsigned long segarecomp_mod_ranges[][4];   // space, offset, length, modes
// ADR 0321: the materialised bytes of the declared m68k.rom ranges (concatenated in range order). Every NATIVE artifact (generated or hand-written fixture) defines them, empty when no ROM range is declared; a Luau artifact cannot declare a ROM range and neither defines nor references them.
#ifdef SEGARECOMP_MOD_NATIVE
extern const unsigned char segarecomp_mod_rom_data[];
#endif
#endif
extern const char segarecomp_mod_effective_sha256[];
#ifdef SEGARECOMP_MOD_AUDIO
// SEG-145-T008: the package's declared command/event mappings, one row per (mapping, value). Only a program built from a package that declares them defines and compiles these.
struct segarecomp_mod_audio_row { const char *mapping; const char *name; unsigned long kind, offset, width, value; };
extern const unsigned long segarecomp_mod_audio_count;
extern const segarecomp_mod_audio_row segarecomp_mod_audio[];
#endif
#if defined(SEGARECOMP_MOD_ASSETS) && !defined(SEGARECOMP_MOD_SET)
// SEG-153-T085 (ADR 0355): the package's declared data assets. Only a program built from a package that declares one defines and compiles these.
extern const unsigned long segarecomp_mod_asset_count;
extern const SegarecompModAssetRow segarecomp_mod_assets[];
#endif
#ifdef SEGARECOMP_MOD_HOOKS
#ifndef SEGARECOMP_MOD_SET
// SEG-138-T012 (ADR 0308): the function hooks of the built program: the artifact's bindings (generated site id, the hook id the provider is called with), the hook phases it registers, and the generated site table.
extern const unsigned long segarecomp_mod_hook_count, segarecomp_mod_hook_phases;
struct segarecomp_mod_hook_binding { const char *id; unsigned long hook_id; };
extern const segarecomp_mod_hook_binding segarecomp_mod_hooks[];
#endif
const GenesisHookSiteInfo *genesis_generated_hook_sites(size_t *count);
#endif
}

namespace {

using namespace segarecomp;

// One running mod: its row of the artifact and everything that is its own. The scheduler instance is where its grants, ranges, staged effects, fault, witness and state live.
struct Member {
  SegarecompModMemberRow row{};
#ifdef SEGARECOMP_MOD_HAS_LUAU
  std::unique_ptr<luau::PhaseProvider> luau;
#endif
  SegaModProvider native_table{};            // the package's provider table (for the drawing mod: with `phase` wrapped)
  std::unique_ptr<GenesisModScheduler> scheduler{std::make_unique<GenesisModScheduler>()};
  GenesisModRange ranges[GENESIS_MOD_RANGES_MAX]{};
  GenesisModHookBinding bindings[GENESIS_MOD_HOOKS_MAX]{};   // SEG-138-T012: must outlive the scheduler
  GenesisModHookScope scopes[GENESIS_MOD_HOOKS_MAX]{};
  std::vector<GenesisModAsset> assets;   // SEG-153-T085: must outlive the scheduler (not copied at attach)
  struct LoadedAsset { int status = -1; std::vector<std::uint8_t> bytes; };   // -1 = not requested yet; the bytes live until the program ends (the pointer handed out stays valid)
  std::vector<LoadedAsset> loaded;
  bool native() const { return row.native_entry != nullptr; }
};

// The program's mods and the render output of the ONE mod that draws (`lead`): a build refuses a set in which two mods declare presentation output (ADR 0327).
struct Mod {
  std::vector<std::unique_ptr<Member>> members;
  Member *lead = nullptr;
  std::unique_ptr<GenesisModSet> set;
#ifdef SEGARECOMP_MOD_HAS_LUAU
  luau::PhaseProvider *provider = nullptr;   // the lead's script provider; null when the lead is native
#endif
  void (*native_phase_entry)(void *, const SegaModHost *) = nullptr;   // the drawing mod's own `phase` (render_adapter::wrapped_phase calls it)
  GenesisModScheduler *scheduler = nullptr;   // the lead's
  GenesisSnapshotModState snapshot{};
  GenesisModAudioEntry audio[GENESIS_MOD_AUDIO_ENTRIES_MAX]{};
  std::string fault_text;
  bool attached = false;
  bool refused = false;
  std::string refusal;
  // round trip
  std::uint64_t checkpoint_frame = 0;
  bool checkpoint_wanted = false, checkpoint_done = false, checkpoint_identical = false, checkpoint_restored = false;
  std::string checkpoint_status, checkpoint_digest, save_path, loaded_digest;
  bool loaded = false;
  std::uint8_t last_overlay_digest[32]{};
  bool have_overlay = false;
  std::uint64_t overlay_ops = 0;
  std::uint32_t checkpoint_depth = 0;   // SEG-138-T012: hook call frames in flight when the round trip was taken
};

Mod g;

std::string hex(const std::uint8_t *p, std::size_t n) {
  static const char d[] = "0123456789abcdef";
  std::string out;
  for (std::size_t i = 0; i < n; ++i) { out += d[p[i] >> 4U]; out += d[p[i] & 15U]; }
  return out;
}

std::string json_escaped(const std::string &text) {
  std::string out;
  for (const char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    out += (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) ? '?' : c;
  }
  return out;
}

// SEG-153-T085 (ADR 0355): where committed rumble requests go. The played program registers the SDL host; a headless program has none (requests are counted, never acted on).
void (*g_rumble_target)(void *ctx, std::uint32_t port, std::uint32_t low, std::uint32_t high, std::uint32_t duration_ms) = nullptr;
void *g_rumble_target_ctx = nullptr;

// One controller port is shared by every member of a set: last writer wins. The member that committed the latest non-zero request owns the port; a stop (a zero request,
// including the scheduler's own cancellation on reset, state load, rewind, fault or detach) is forwarded only from the owner, so stopping one member's earlier rumble never cuts
// another member's newer one. No mixing: the latest request replaces the previous one on the pad.
const Member *g_rumble_owner[2] = {nullptr, nullptr};
bool g_again = false;   // ADR 0420: see segarecomp_mod_set_again
std::uint64_t g_rumble_forwarded = 0, g_rumble_ignored_stops = 0;

void rumble_sink(void *ctx, std::uint32_t port, std::uint32_t low, std::uint32_t high, std::uint32_t duration_ms) {
  const Member *m = static_cast<const Member *>(ctx);
  if (port < 1U || port > 2U) return;
  const Member *&owner = g_rumble_owner[port - 1U];
  if ((low == 0U && high == 0U) || duration_ms == 0U) {
    if (owner != nullptr && owner != m) { ++g_rumble_ignored_stops; return; }
    owner = nullptr;
  } else {
    owner = m;
  }
  if (g_again) return;
  ++g_rumble_forwarded;
  if (g_rumble_target != nullptr) g_rumble_target(g_rumble_target_ctx, port, low, high, duration_ms);
}

void log_sink(void *, const char *line, std::uint32_t length) {
  if (g_again) return;
  std::fprintf(stderr, "MOD_LOG {\"line\":\"%s\"}\n", json_escaped(std::string(line, length)).c_str());
}

void hex_bytes(const char *text, std::uint8_t out[32]) {
  for (unsigned i = 0; i < 32U; ++i) out[i] = static_cast<std::uint8_t>(std::strtoul(std::string(text + i * 2U, 2U).c_str(), nullptr, 16));
}

// A saved state belongs to the effective image and to the variant: one mod's package identity, or a set's composite identity (membership, order, member builds and the composed image).
const char *variant_identity_text() {
#ifdef SEGARECOMP_MOD_SET
  return segarecomp_mod_set_identity;
#else
  return g.lead->row.identity;
#endif
}

void snapshot_identity(GenesisSnapshotIdentity &id) {
  std::memset(&id, 0, sizeof id);
  hex_bytes(segarecomp_mod_effective_sha256, id.source_sha256);
  hex_bytes(variant_identity_text(), id.variant_sha256);
}


namespace ra = segarecomp::render_adapter;

// SEG-148-T015: the Genesis scheduler as the shared render adapter sees it (mod_render_adapter.hpp). Every rule of the adapter is unchanged; only these accessors are this host's.
bool bind_in_render() { return g.scheduler != nullptr && g.scheduler->in_callback != 0U && g.scheduler->phase == SEGA_MOD_PHASE_RENDER; }
void bind_fault(const char *cause) { genesis_mod_fault_current(cause); }
bool bind_granted(unsigned capability) { return g.scheduler != nullptr && sega_mod_is_granted(&g.scheduler->host, capability); }
bool bind_callback_ok() { return g.scheduler->fault_status == SEGA_MOD_OK && g.scheduler->external_cause == nullptr; }
bool bind_usable() { return g.attached && g.scheduler->fault.faulted == 0U && g.scheduler->disabled == 0U; }
bool bind_exact() { return g.scheduler != nullptr && g.scheduler->exact_frame != 0U; }
int bind_present(const ra::ExactFrame &f) {
  const GenesisRasterCapture *raster = g.scheduler->runtime != nullptr ? g.scheduler->runtime->live_raster : nullptr;
  GenesisModExactFrame ef{};
  ef.work_ram = f.work_ram;
  ef.vram = f.vram;
  ef.lines = f.lines;
  ef.line_count = f.line_count;
  ef.width = f.width; ef.height = f.height; ef.side = f.side; ef.requested = f.requested;
  ef.vram_frame_start = raster != nullptr && f.vram != nullptr && f.vram == raster->frame.vram_start ? 1U : 0U;   // a journaled frame hands out the frame-start VRAM, any other the producer's end-of-frame image
  return genesis_mod_scheduler_present(g.scheduler, &ef);
}
// The render callback of guest frame N runs right after frame N ended; the host produces the frame that callback describes when the runtime counts N + 2 (the producer sees the work-RAM snapshot taken one onset
// earlier, as for every route).
bool bind_epoch_current(std::uint64_t frame) { return g.scheduler->runtime != nullptr && frame + 2U == g.scheduler->runtime->virtual_frame_count; }
const std::uint8_t *bind_render_copy() { return g.scheduler->render_copy_valid != 0U ? g.scheduler->render_copy : nullptr; }
const GenesisFrameExtension *bind_target() {
  return g.scheduler != nullptr && g.scheduler->runtime != nullptr && g.scheduler->runtime->live_raster != nullptr ? g.scheduler->runtime->live_raster->extension : nullptr;
}
bool bind_script_view(ra::RenderView &v) {
#ifdef SEGARECOMP_MOD_HAS_LUAU
  if (g.provider != nullptr) {
    v = ra::RenderView{};
    v.ops = &g.provider->overlay(); v.layers = &g.provider->layers(); v.scene = &g.provider->scene(); v.sprites = &g.provider->sprites();
    return true;
  }
#endif
  (void)v;
  return false;
}
ra::Binding genesis_binding() {
  ra::Binding b;
  b.in_render = bind_in_render; b.fault = bind_fault; b.granted = bind_granted; b.callback_ok = bind_callback_ok; b.usable = bind_usable; b.exact = bind_exact; b.present = bind_present;
  b.epoch_current = bind_epoch_current; b.render_copy = bind_render_copy; b.target = bind_target; b.script_view = bind_script_view;
  return b;
}

}  // namespace

namespace {

// SEG-144-T007: a restore refusal can come from a watchdog or memory fault inside a mod's load, which depends on host timing. The refusal report carries the same marker as MOD_SUMMARY.
bool any_nondeterministic() {
#ifdef SEGARECOMP_MOD_HAS_LUAU
  for (const auto &m : g.members)
    if (m->luau && m->luau->nondeterministic()) return true;
#endif
  return false;
}

bool refuse_begin(const std::string &cls) {
  g.refused = true; g.refusal = cls;
  std::fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\"}\n", cls.c_str());
  return false;
}

// The rows of the program's mods, in set order. A single-mod program describes its own artifact symbols as one row.
std::vector<SegarecompModMemberRow> artifact_rows() {
#ifdef SEGARECOMP_MOD_SET
  return std::vector<SegarecompModMemberRow>(segarecomp_mod_set_members, segarecomp_mod_set_members + segarecomp_mod_set_count);
#else
  SegarecompModMemberRow row{};
#ifdef SEGARECOMP_MOD_NATIVE
  row.id = segarecomp_mod_id; row.identity = segarecomp_mod_identity; row.capabilities = segarecomp_mod_capabilities;
  row.required[0] = segarecomp_mod_caps_required[0]; row.required[1] = segarecomp_mod_caps_required[1];
  row.optional[0] = segarecomp_mod_caps_optional[0]; row.optional[1] = segarecomp_mod_caps_optional[1];
  row.native_entry = segarecomp_mod_provider;
  row.rom_data = segarecomp_mod_rom_data;
#ifdef SEGARECOMP_MOD_ASSETS
  row.asset_count = segarecomp_mod_asset_count;
  row.assets = segarecomp_mod_assets;
#endif
#else
  row.id = segarecomp_luau_mod_id; row.identity = segarecomp_luau_identity; row.capabilities = segarecomp_luau_capabilities;
  row.luau_artifact = segarecomp_luau_artifact; row.luau_artifact_size = segarecomp_luau_artifact_size; row.luau_bytecode_digest = segarecomp_luau_bytecode_digest;
  row.luau_memory_bytes = segarecomp_luau_memory_bytes; row.luau_budget_units = segarecomp_luau_budget_units;
#endif
  row.state_schema = segarecomp_mod_state_schema;
  row.range_count = segarecomp_mod_range_count;
  row.ranges = segarecomp_mod_ranges;
  return {row};
#endif
}

// SEG-153-T085 (ADR 0355): the installed data assets. A declared asset is read from <program folder>/<row.file> on its FIRST request only, checked against the approved package's size and
// SHA-256, and kept for the rest of the run; a failure is remembered (never retried per frame) and reported once. Nothing is read for a program or member that requests nothing.
constexpr std::uint64_t kAssetBytesMax = 64ULL * 1024ULL * 1024ULL;   // all loaded assets of the program together
std::uint64_t g_asset_bytes = 0;

std::filesystem::path program_folder() {
  static std::filesystem::path folder;
  static bool known = false;
  if (known) return folder;
  known = true;
  std::error_code ec;
#if defined(_WIN32)
  std::wstring buffer(32768, L'\0');
  const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (n != 0 && n < buffer.size()) folder = std::filesystem::path(buffer.substr(0, n)).parent_path();
#elif defined(__APPLE__)
  std::uint32_t size = 0;
  (void)_NSGetExecutablePath(nullptr, &size);
  std::string buffer(size, '\0');
  if (size != 0 && _NSGetExecutablePath(buffer.data(), &size) == 0) folder = std::filesystem::weakly_canonical(std::filesystem::path(buffer.c_str()), ec).parent_path();
#else
  std::string buffer(32768, '\0');
  const ssize_t n = readlink("/proc/self/exe", buffer.data(), buffer.size());
  if (n > 0 && static_cast<std::size_t>(n) < buffer.size()) folder = std::filesystem::path(buffer.substr(0, static_cast<std::size_t>(n))).parent_path();
#endif
  if (ec) folder.clear();
  return folder;
}

// ADR 0417: `std::filesystem::file_size` and `read_symlink` need libc++'s file operations, whose 128-bit division pulls the bundled compiler's own runtime into the program; that runtime's
// memcpy, memset and memcmp then replace the C library's for the whole game. So Linux asks the system directly.
std::uintmax_t asset_file_size(const std::filesystem::path &file, std::error_code &ec) {
#if defined(_WIN32) || defined(__APPLE__)
  return std::filesystem::file_size(file, ec);
#else
  struct stat info;
  if (stat(file.c_str(), &info) == 0 && S_ISREG(info.st_mode)) return static_cast<std::uintmax_t>(info.st_size);
  ec = std::make_error_code(std::errc::no_such_file_or_directory);
  return 0;
#endif
}

void report_asset(const Member &m, std::uint32_t index, const char *status) {
  std::fprintf(stderr, "MOD_ASSET {\"mod\":\"%s\",\"path\":\"%s\",\"status\":\"%s\"}\n", m.row.id, json_escaped(m.row.assets[index].path).c_str(), status);
}

int load_asset(void *ctx, std::uint32_t index, const std::uint8_t **data, std::uint32_t *size) {
  Member &m = *static_cast<Member *>(ctx);
  if (index >= m.loaded.size()) return SEGA_MOD_E_ASSET_UNDECLARED;
  Member::LoadedAsset &a = m.loaded[index];
  if (a.status < 0) {
    const SegarecompModAssetRow &row = m.row.assets[index];
    const std::filesystem::path folder = program_folder();
    std::error_code ec;
    const std::filesystem::path file = folder / std::filesystem::path(row.file);
    const std::uintmax_t on_disk = folder.empty() ? 0 : asset_file_size(file, ec);
    if (folder.empty() || ec) a.status = SEGA_MOD_E_ASSET_MISSING;
    else if (on_disk != row.size || row.size > 0xFFFFFFFFULL) a.status = SEGA_MOD_E_ASSET_CORRUPT;
    else if (g_asset_bytes + row.size > kAssetBytesMax) a.status = SEGA_MOD_E_BUDGET;
    else {
      std::ifstream in(file, std::ios::binary);
      a.bytes.resize(static_cast<std::size_t>(row.size));
      if (!in || !in.read(reinterpret_cast<char *>(a.bytes.data()), static_cast<std::streamsize>(a.bytes.size()))) a.status = SEGA_MOD_E_ASSET_MISSING;
      else if (sha256_hex(std::span<const std::uint8_t>(a.bytes.data(), a.bytes.size())) != row.sha256) a.status = SEGA_MOD_E_ASSET_CORRUPT;
      else a.status = SEGA_MOD_OK;
      if (a.status != SEGA_MOD_OK) std::vector<std::uint8_t>().swap(a.bytes);
    }
    if (a.status == SEGA_MOD_OK) g_asset_bytes += a.bytes.size();
    else report_asset(m, index, a.status == SEGA_MOD_E_ASSET_MISSING ? "missing" : a.status == SEGA_MOD_E_ASSET_CORRUPT ? "corrupt" : "budget");
  }
  if (a.status != SEGA_MOD_OK) return a.status;
  *data = a.bytes.data();
  *size = static_cast<std::uint32_t>(a.bytes.size());
  return SEGA_MOD_OK;
}

// ADR 0419: the drawing mod's callback with both kinds of output around it: the canvas first, so that a picture it left incomplete faults the callback before the overlays are committed.
bool wants_canvas(const SegarecompModMemberRow &row) { return (std::string(",") + row.capabilities + ",").find(",render.canvas,") != std::string::npos; }
bool wants_players(const SegarecompModMemberRow &row) { return (std::string(",") + row.capabilities + ",").find(",render.players,") != std::string::npos; }
void canvas_phase(void *state, const SegaModHost *host) {
  if (host->phase != SEGA_MOD_PHASE_RENDER) { g.native_phase_entry(state, host); return; }
  canvas::begin();
  players::begin();
  g.native_phase_entry(state, host);
  canvas::finish();
  players::finish();
}

// Loads one member's provider and fills its scheduler configuration. False = refused (reported).
bool configure(Member &m, bool lead, GenesisModConfig &c) {
  c = GenesisModConfig{};
  c.mod_id = m.row.id;
  if (m.native()) {
#ifdef SEGARECOMP_MOD_HAS_NATIVE
    void *native_state = nullptr;
    const SegaModProvider *native = m.row.native_entry(&native_state);
    if (native == nullptr || native->phase == nullptr) return refuse_begin("E_ABI_ENTRY_MISSING");
    std::memcpy(&m.native_table, native, native->size < sizeof m.native_table ? native->size : sizeof m.native_table);   // a table smaller than the ABI's is refused by the scheduler's negotiation (E_ABI_TABLE_SIZE), never read past
    if (lead) {   // only the drawing mod stages render output; the others have no render API (no presentation capability)
      g.native_phase_entry = native->phase;
      m.native_table.phase = ra::wrapped_phase;
      c.render_api = ra::render_api();
      if (wants_canvas(m.row)) { canvas::bind(canvas::Binding{bind_in_render, bind_fault, bind_callback_ok, bind_usable}); c.canvas_api = canvas::api(); }
      if (wants_players(m.row)) { players::bind(players::Binding{bind_in_render, bind_fault, bind_callback_ok, bind_usable, genesis_mod_processor}); c.players_api = players::api(); }
    }
    c.provider = &m.native_table;
    c.provider_state = native_state;
    c.phase_mask = (1U << SEGA_MOD_PHASE_RESET) | (1U << SEGA_MOD_PHASE_FRAME_BEGIN) | (1U << SEGA_MOD_PHASE_INPUT) | (1U << SEGA_MOD_PHASE_POST_INPUT) | (1U << SEGA_MOD_PHASE_FRAME_END) | (1U << SEGA_MOD_PHASE_RENDER);
    c.required[0] = m.row.required[0]; c.required[1] = m.row.required[1];
    c.optional[0] = m.row.optional[0]; c.optional[1] = m.row.optional[1];
#ifdef SEGARECOMP_MOD_VIEWER
    c.vdp_helpers = ra::vdp_helpers();   // SEG-152-T004: the host's own pure VDP functions (ABI 1 GenesisCompatHost), re-exported through the ABI 2 Genesis table
#endif
#else
    return refuse_begin("E_PROVIDER_ENTRY");
#endif
  } else {
#ifdef SEGARECOMP_MOD_HAS_LUAU
    const std::span<const std::uint8_t> stored(m.row.luau_artifact, static_cast<std::size_t>(m.row.luau_artifact_size));
    const luau::CompileResult loaded = luau::load_stored(m.row.identity, stored, m.row.luau_bytecode_digest);
    if (!loaded.ok) return refuse_begin(loaded.rejection.code);
    luau::HostConfig host;
    for (const char *p = m.row.capabilities; *p != '\0';) {
      const char *end = std::strchr(p, ',');
      const std::string name = end != nullptr ? std::string(p, end) : std::string(p);
      if (!name.empty()) host.capabilities.push_back(name);
      if (end == nullptr) break;
      p = end + 1;
    }
    luau::Limits limits = luau::policy_limits();
    if (m.row.luau_memory_bytes != 0 && m.row.luau_memory_bytes < limits.memory_bytes) limits.memory_bytes = m.row.luau_memory_bytes;
    if (m.row.luau_budget_units != 0 && m.row.luau_budget_units < limits.callback_units) limits.callback_units = m.row.luau_budget_units;
    std::string error;
    m.luau = luau::PhaseProvider::create(m.row.identity, loaded.compiled, limits, host, [](const char *cause) { genesis_mod_fault_current(cause); }, error);
    if (!m.luau) return refuse_begin(error);
    c.provider = m.luau->provider();
    c.provider_state = m.luau->state();
    c.phase_mask = m.luau->phase_mask();
    m.luau->capabilities(c.required);
    if ((c.required[0] >> SEGA_MOD_CAP_FRAME_VDP & 1U) != 0U) return refuse_begin("E_CAPABILITY_UNSUPPORTED");   // ADR 0320: the exact-frame callback is a native ABI 2 feature
#else
    return refuse_begin("E_PROVIDER_ENTRY");
#endif
  }
#ifdef SEGARECOMP_MOD_HOOKS
  if (m.native()) {   // SEG-138-T012: every binding must name a site of the generated table (the build checked the same; a program must never run with a binding that can never fire), and the hook phases are registered with it
    std::size_t site_count = 0;
    const GenesisHookSiteInfo *sites = genesis_generated_hook_sites(&site_count);
#ifdef SEGARECOMP_MOD_SET
    const std::size_t hook_count = m.row.hook_count;
    const std::uint32_t hook_phases = static_cast<std::uint32_t>(m.row.hook_phases);
#else
    const std::size_t hook_count = segarecomp_mod_hook_count;
    const std::uint32_t hook_phases = static_cast<std::uint32_t>(segarecomp_mod_hook_phases);
#endif
    if (hook_count > GENESIS_MOD_HOOKS_MAX) return refuse_begin("E_HOOK_BINDING");
    for (std::size_t i = 0; i < hook_count; ++i) {
#ifdef SEGARECOMP_MOD_SET
      const char *id = m.row.hooks[i].id;
      m.bindings[i] = GenesisModHookBinding{id, static_cast<std::uint32_t>(m.row.hooks[i].hook_id)};
      m.scopes[i] = GenesisModHookScope{static_cast<std::uint32_t>(m.row.hooks[i].modes), static_cast<std::uint32_t>(m.row.hooks[i].reads)};
#else
      const char *id = segarecomp_mod_hooks[i].id;
      m.bindings[i] = GenesisModHookBinding{id, static_cast<std::uint32_t>(segarecomp_mod_hooks[i].hook_id)};
#endif
      bool found = false;
      for (std::size_t site = 0; site < site_count; ++site) found = found || std::strcmp(sites[site].id, id) == 0;
      if (!found) return refuse_begin("E_HOOK_BINDING");
    }
    if (hook_count != 0U) {
      c.hooks = m.bindings;
      c.hook_scopes = m.scopes;
      c.hook_count = static_cast<std::uint32_t>(hook_count);
      c.sites = sites;
      c.site_count = static_cast<std::uint32_t>(site_count);
      c.phase_mask |= hook_phases;
    }
  }
#endif
  std::uint32_t rom_bytes = 0;   // the ROM bytes are the sum of the ROM-space range lengths; the scheduler checks the sum against its bound and refuses a mismatch
  for (unsigned long i = 0; i < m.row.range_count && i < GENESIS_MOD_RANGES_MAX; ++i) {
    m.ranges[i] = GenesisModRange{static_cast<std::uint32_t>(m.row.ranges[i][0]), static_cast<std::uint32_t>(m.row.ranges[i][1]), static_cast<std::uint32_t>(m.row.ranges[i][2]), static_cast<std::uint32_t>(m.row.ranges[i][3])};
    if (m.ranges[i].space == SEGA_GEN_SPACE_M68K_ROM) rom_bytes += m.ranges[i].length;
  }
  c.ranges = m.ranges;
  c.range_count = static_cast<std::uint32_t>(m.row.range_count);
  c.rom_data = rom_bytes != 0 ? m.row.rom_data : nullptr;   // a Luau program has no ROM range (the capability is native-only), so rom_bytes is 0 there
  c.rom_data_bytes = rom_bytes;
#ifdef SEGARECOMP_MOD_AUDIO
  for (unsigned long i = 0; i < segarecomp_mod_audio_count && i < GENESIS_MOD_AUDIO_ENTRIES_MAX; ++i) {
    const segarecomp_mod_audio_row &r = segarecomp_mod_audio[i];
    g.audio[i] = GenesisModAudioEntry{r.mapping, r.name, static_cast<std::uint32_t>(r.kind), static_cast<std::uint32_t>(r.offset), static_cast<std::uint32_t>(r.width), static_cast<std::uint32_t>(r.value)};
  }
  c.audio = g.audio;
  c.audio_count = static_cast<std::uint32_t>(segarecomp_mod_audio_count);   // a count above the bound is refused by the scheduler, never truncated
#endif
  c.state_schema = static_cast<std::uint32_t>(m.row.state_schema);
  c.log_sink = log_sink;
  c.rumble_sink = rumble_sink;
  c.rumble_ctx = &m;
  m.assets.clear();
  for (unsigned long i = 0; i < m.row.asset_count && m.row.assets != nullptr; ++i) m.assets.push_back(GenesisModAsset{m.row.assets[i].path});
  m.loaded.assign(m.assets.size(), Member::LoadedAsset{});
  c.assets = m.assets.empty() ? nullptr : m.assets.data();
  c.asset_load = load_asset;
  c.asset_ctx = &m;
  c.asset_count = static_cast<std::uint32_t>(m.row.asset_count);   // a count above the bound is refused by the scheduler (E_ASSET_TABLE), never truncated
  hex_bytes(m.row.identity, c.identity_sha256);
  return true;
}

bool draws(const SegarecompModMemberRow &row) {
  const std::string names = std::string(",") + row.capabilities + ",";
  return names.find(",overlay.rgba,") != std::string::npos || names.find(",scenery.words,") != std::string::npos || names.find(",frame.vdp,") != std::string::npos || wants_canvas(row) || wants_players(row);
}

}  // namespace

extern "C" {

// SEG-153-T085 (ADR 0355): the played program routes committed rumble requests (port 1/2, strengths, duration) to its host; NULL detaches.
void segarecomp_mod_set_rumble_target(void (*target)(void *ctx, std::uint32_t port, std::uint32_t low, std::uint32_t high, std::uint32_t duration_ms), void *ctx) {
  g_rumble_target = target;
  g_rumble_target_ctx = ctx;
}

// ADR 0419: whether the program holds a mod that draws on the canvas (known before it is attached: the window is opened for it), and what it described last.
int segarecomp_mod_has_canvas(void) {
  for (const SegarecompModMemberRow &row : artifact_rows()) if (wants_canvas(row)) return 1;
  return 0;
}
const SvCanvasStore *segarecomp_mod_canvas(void) { return canvas::store(); }

// ADR 0420: the pictures the drawing mod made for each player (NULL = this program's mods make none), whether two computers play together, and whether frames the player has seen already are being run again: a mod does then
// what it did before, but its log lines and its rumble have had their effect.
const SvPlayersStore *segarecomp_mod_players(void) { return players::store(); }
void segarecomp_mod_set_online(int online) { players::set_online(online != 0); }
void segarecomp_mod_set_again(int again) { g_again = again != 0; }

// 0 = the mods are attached; nonzero = refused (the program must not run a half-configured mod: the caller exits).
int segarecomp_capture_mod_begin(GenesisRuntime *runtime) {
  const std::vector<SegarecompModMemberRow> rows = artifact_rows();
  if (rows.empty() || rows.size() > GENESIS_MOD_SET_MEMBERS_MAX) { (void)refuse_begin("E_SET_SIZE"); return 1; }
  g.members.clear();
  for (const SegarecompModMemberRow &row : rows) {
    g.members.push_back(std::make_unique<Member>());
    g.members.back()->row = row;
  }
  g.lead = g.members.front().get();
  for (const auto &m : g.members)
    if (draws(m->row)) { g.lead = m.get(); break; }
  g.scheduler = g.lead->scheduler.get();
  std::vector<GenesisModConfig> configs(g.members.size());
  std::vector<GenesisModScheduler *> schedulers;
  for (std::size_t i = 0; i < g.members.size(); ++i) {
    if (!configure(*g.members[i], g.members[i].get() == g.lead, configs[i])) return 1;
    schedulers.push_back(g.members[i]->scheduler.get());
  }
#ifdef SEGARECOMP_MOD_HAS_LUAU
  g.provider = g.lead->luau.get();
#endif
  ra::bind(genesis_binding(), canvas_phase);
  const char *why = "";
#ifdef SEGARECOMP_MOD_SET
  std::uint8_t identity[32];
  hex_bytes(segarecomp_mod_set_identity, identity);
  g.set = std::make_unique<GenesisModSet>();
  std::uint32_t member = 0;
  if (genesis_mod_set_attach(g.set.get(), runtime, schedulers.data(), configs.data(), static_cast<std::uint32_t>(configs.size()), identity, &why, &member) != 0) { (void)refuse_begin(why); return 1; }
#else
  if (genesis_mod_scheduler_attach(schedulers.front(), runtime, &configs.front(), &why) != 0) { (void)refuse_begin(why); return 1; }
#endif
  g.attached = true;
#ifdef SEGARECOMP_MOD_SET
  genesis_mod_set_snapshot_state(g.set.get(), &g.snapshot);
#else
  genesis_mod_snapshot_state(g.scheduler, &g.snapshot);
#endif
#ifndef SEGARECOMP_MOD_VIEWER   // the played program has the viewer's own save-state / rewind service; these seams are the headless capture's
  if (const char *text = std::getenv("SEGARECOMP_MOD_CHECKPOINT"); text != nullptr && *text != '\0') {
    char *end = nullptr;
    g.checkpoint_frame = std::strtoull(text, &end, 10);
    g.checkpoint_wanted = end != nullptr && *end == '\0';
  }
  if (const char *path = std::getenv("SEGARECOMP_MOD_SAVE"); path != nullptr && *path != '\0') g.save_path = path;   // the checkpoint's container is also written here (a fresh program can load it)
  if (const char *path = std::getenv("SEGARECOMP_MOD_LOAD"); path != nullptr && *path != '\0') {
    std::ifstream in(path, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    GenesisSnapshotMachine machine{};
    machine.runtime = runtime;
    machine.mod = &g.snapshot;
    GenesisSnapshotIdentity id;
    snapshot_identity(id);
    const GenesisSnapshotStatus st = bytes.empty() ? GENESIS_SNAPSHOT_TRUNCATED : genesis_snapshot_restore(&machine, &id, bytes.data(), static_cast<std::uint32_t>(bytes.size()));
    if (st != GENESIS_SNAPSHOT_OK) {
      g.refused = true; g.refusal = std::string("E_STATE_RESTORE:") + genesis_snapshot_status_text(st);
      std::fprintf(stderr, "MOD_REFUSED {\"class\":\"E_STATE_RESTORE\",\"status\":\"%s\",\"nondeterministic\":%s}\n", genesis_snapshot_status_text(st), any_nondeterministic() ? "true" : "false");
      return 1;
    }
    g.loaded = true;
    g.loaded_digest = hex(bytes.data() + bytes.size() - 32U, 32U);
  }
#endif
  for (const auto &m : g.members) {
    char hooks_text[32] = "";
#if defined(SEGARECOMP_MOD_HOOKS)
    if (m->native()) std::snprintf(hooks_text, sizeof hooks_text, ",\"hooks\":%u", static_cast<unsigned>(m->scheduler->config.hook_count));
#endif
    if (m->native())
      std::fprintf(stderr, "MOD_LOADED {\"mod\":\"%s\",\"kind\":\"native\",\"package_identity\":\"%s\",\"capabilities\":\"%s\",\"ranges\":%lu%s}\n", m->row.id, m->row.identity, m->row.capabilities, m->row.range_count, hooks_text);
    else
      std::fprintf(stderr, "MOD_LOADED {\"mod\":\"%s\",\"package_identity\":\"%s\",\"bytecode_digest\":\"%s\",\"capabilities\":\"%s\",\"ranges\":%lu}\n", m->row.id, m->row.identity, m->row.luau_bytecode_digest, m->row.capabilities, m->row.range_count);
  }
#ifdef SEGARECOMP_MOD_SET
  std::fprintf(stderr, "MOD_SET_LOADED {\"set_identity\":\"%s\",\"mods\":%zu}\n", segarecomp_mod_set_identity, g.members.size());
#endif
  return 0;
}

// SEG-138-T010: the snapshot seam of the attached scheduler (the viewer's state service points GenesisSnapshotMachine::mod at it). SEG-146-T006: the headless program's session checkpoint digest uses it too,
// so it is defined for every build of this file (it is inside the extern "C" block opened above).
const GenesisSnapshotModState *segarecomp_scheduled_mod_snapshot(void) { return g.attached ? &g.snapshot : nullptr; }

#ifdef SEGARECOMP_MOD_VIEWER
// SEG-138-T010: the compatibility table that presents the mod's render output.

const GenesisNativeCompat *segarecomp_patch_provider(void **state_out) {
  *state_out = nullptr;
  return ra::compat_table();
}
#endif

// Between runner slices: the optional save/restore round trip.
void segarecomp_capture_mod_checkpoint(GenesisRuntime *runtime) {
  if (!g.attached || !g.checkpoint_wanted || g.checkpoint_done || runtime->virtual_frame_count < g.checkpoint_frame) return;
  g.checkpoint_done = true;
  if (runtime->function_hooks != nullptr) g.checkpoint_depth = runtime->function_hooks->depth;
  GenesisSnapshotMachine machine{};
  machine.runtime = runtime;
  machine.mod = &g.snapshot;
  GenesisSnapshotIdentity id;
  snapshot_identity(id);
  GenesisSnapshotBuffer first{nullptr, 0}, second{nullptr, 0};
  GenesisSnapshotStatus st = genesis_snapshot_capture(&machine, &id, nullptr, &first);
  if (st != GENESIS_SNAPSHOT_OK) { g.checkpoint_status = std::string("capture:") + genesis_snapshot_status_text(st); return; }
  st = genesis_snapshot_restore(&machine, &id, first.data, first.size);
  g.checkpoint_restored = st == GENESIS_SNAPSHOT_OK;
  if (!g.checkpoint_restored) { g.checkpoint_status = std::string("restore:") + genesis_snapshot_status_text(st); genesis_snapshot_buffer_free(&first); return; }
  st = genesis_snapshot_capture(&machine, &id, nullptr, &second);
  g.checkpoint_identical = st == GENESIS_SNAPSHOT_OK && first.size == second.size && std::memcmp(first.data, second.data, first.size) == 0;
  g.checkpoint_status = g.checkpoint_identical ? "ok" : "differs";
  g.checkpoint_digest = hex(first.data + first.size - 32U, 32U);
  if (!g.save_path.empty()) {
    std::ofstream out(g.save_path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(first.data), static_cast<std::streamsize>(first.size));
    if (!out) g.checkpoint_status = "save_failed";
  }
  genesis_snapshot_buffer_free(&first);
  genesis_snapshot_buffer_free(&second);
}

}  // extern "C"

namespace {
// One mod's report as a JSON object. The checkpoint, loaded-state and overlay fields describe the whole program in a single-mod run; a set reports them once (MOD_SET_SUMMARY).
std::string member_summary(const Member &m, bool lead) {
  GenesisModScheduler &s = *m.scheduler;
  std::uint8_t digest[32];
  genesis_mod_write_log_digest(&s, digest);
  std::size_t op_count = 0;
  std::string overlay_hex;
  if (lead) {
    const ra::RenderView view = ra::render_view();
    op_count = view.ops->size();
    if (op_count != 0U) {
      const luau::OverlayImage image = luau::rasterize_overlay(*view.ops);
      overlay_hex = sha256_hex(std::span<const std::uint8_t>(image.rgba.data(), image.rgba.size()));
    }
  }
  bool nondeterministic = false;
#ifdef SEGARECOMP_MOD_HAS_LUAU
  nondeterministic = m.luau && m.luau->nondeterministic();
#endif
  char text[1024];
  std::snprintf(text, sizeof text, "\"mod\":\"%s\",\"faulted\":%s,\"fault\":\"%s\",\"callbacks\":%llu,\"committed_writes\":%llu,\"write_digest\":\"%s\",\"overlay_ops\":%llu,\"overlay_sha256\":\"%s\",\"nondeterministic\":%s,\"rumble_requests\":%llu,\"asset_loads\":%llu",
                m.row.id, s.fault.faulted != 0U ? "true" : "false", s.fault.faulted != 0U ? json_escaped(s.fault.text).c_str() : "", static_cast<unsigned long long>(s.callbacks_run + s.exact_calls),
                static_cast<unsigned long long>(s.write_total), hex(digest, 32).c_str(), static_cast<unsigned long long>(op_count), overlay_hex.c_str(), nondeterministic ? "true" : "false", static_cast<unsigned long long>(s.rumble_requests), static_cast<unsigned long long>(std::count_if(m.loaded.begin(), m.loaded.end(), [](const Member::LoadedAsset &a) { return a.status == SEGA_MOD_OK; })));
  return text;
}
// SEG-138-T012: the hook counters (callbacks delivered by phase, and the loud non-altering skips: abandoned, unproven caller, frame stack full); only a hooked mod reports them
std::string hook_summary(const Member &m) {
#ifdef SEGARECOMP_MOD_HOOKS
  if (!m.native() || m.scheduler->config.hook_count == 0U) return {};
  const GenesisModScheduler &s = *m.scheduler;
  char text[240];
  std::snprintf(text, sizeof text, ",\"hooks\":{\"entry\":%llu,\"exit\":%llu,\"abandoned\":%llu,\"unproven\":%llu,\"overflowed\":%llu,\"checkpoint_depth\":%u}", static_cast<unsigned long long>(s.hook_calls[0]), static_cast<unsigned long long>(s.hook_calls[1]),
                static_cast<unsigned long long>(s.hook_skips[1]), static_cast<unsigned long long>(s.hook_skips[2]), static_cast<unsigned long long>(s.hook_skips[3]), static_cast<unsigned>(g.checkpoint_depth));
  return text;
#else
  (void)m;
  return {};
#endif
}
}  // namespace

extern "C" {

// After the run: the MOD_SUMMARY line (a set: MOD_SET_SUMMARY with one entry per mod in set order) and the detach.
void segarecomp_capture_mod_end(GenesisRuntime *runtime) {
  (void)runtime;
  if (!g.attached) return;
  char state[512];
  std::snprintf(state, sizeof state, "\"roundtrip\":{\"requested\":%s,\"frame\":%llu,\"status\":\"%s\",\"state_sha256\":\"%s\"},\"loaded_state_sha256\":\"%s\"", g.checkpoint_wanted ? "true" : "false",
                static_cast<unsigned long long>(g.checkpoint_frame), g.checkpoint_wanted ? (g.checkpoint_done ? g.checkpoint_status.c_str() : "not_reached") : "none", g.checkpoint_digest.c_str(), g.loaded_digest.c_str());
#ifdef SEGARECOMP_MOD_SET
  std::string members;
  for (const auto &m : g.members) members += std::string(members.empty() ? "{" : ",{") + member_summary(*m, m.get() == g.lead) + (m.get() == g.lead ? canvas::report() + players::report() : std::string()) + hook_summary(*m) + "}";
  std::fprintf(stderr, "MOD_SET_SUMMARY {\"set_identity\":\"%s\",\"members\":[%s],\"rumble_output\":{\"forwarded\":%llu,\"ignored_stops\":%llu},%s}\n", segarecomp_mod_set_identity, members.c_str(),
               static_cast<unsigned long long>(g_rumble_forwarded), static_cast<unsigned long long>(g_rumble_ignored_stops), state);
  genesis_mod_set_detach(g.set.get());
#else
  std::fprintf(stderr, "MOD_SUMMARY {%s,%s%s}\n", (member_summary(*g.lead, true) + canvas::report() + players::report()).c_str(), state, hook_summary(*g.lead).c_str());
  genesis_mod_scheduler_detach(g.scheduler);
#endif
}

}  // extern "C"
