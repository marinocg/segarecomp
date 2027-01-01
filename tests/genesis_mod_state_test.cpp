// SEG-138-T006 (ADR 0299): mod-owned state in the Genesis save-state / rewind container (`MODSTATE`). A project-authored synthetic program and a native ABI 2 provider with a blob state
// (a frame counter) run under the ONE mod scheduler; the SEG-131 snapshot codec carries the scheduler state and the provider's blob. No ROM, no host clock.
#include "genesis_snapshot.h"
#include "genesis_viewer_state.h"
#include "mod_scheduler.h"
#include "runtime.h"
#include "sv_state.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

int failures = 0;
void check(bool value, const std::string &message) {
  if (!value) {
    std::printf("FAIL: %s\n", message.c_str());
    ++failures;
  }
}

constexpr uint64_t cap(unsigned id) { return UINT64_C(1) << id; }
constexpr uint32_t bit(uint32_t phase) { return 1U << phase; }

// ---- the synthetic program (the shape of genesis_mod_scheduler_test.cpp) ----
GenesisControlTransfer synthetic_dispatch(GenesisRuntime *rt) {
  rt->d[2] += 1U;
  rt->work_ram[0x10] = static_cast<uint8_t>(rt->work_ram[0x10] + 1U);
  return genesis_runtime_retire_m68k_instruction(rt, 4U, rt->pc);
}
void setup(GenesisRuntime &r) {
  std::memset(static_cast<void *>(&r), 0, sizeof(r));
  r.pc = 0x200U;
  r.sr = 0x2700U;
  r.devices.vdp.registers[1] = 0x44;
  r.devices.vdp.registers[12] = 0x81;
}
void run_to_frame(GenesisRuntime &r, uint64_t frame) {
  for (uint32_t guard = 0; r.virtual_frame_count < frame; ++guard) {
    if (guard > 100000U || genesis_runtime_run(&r, synthetic_dispatch, 997U).kind != GENESIS_RUNNER_RESOURCE_LIMIT) {
      check(false, "the synthetic program did not advance");
      return;
    }
  }
}

// ---- the native mod: a frame counter in its own memory, mirrored into work RAM; its state blob is the counter ----
struct ModMem {
  uint32_t counter = 0;
  bool refuse_load = false;     // refuses the NEXT load only (the restore blob); taking the previous state back then succeeds
  bool refuse_always = false;   // refuses every load: it cannot even take its own previous state back
  uint32_t loads = 0;
  uint32_t processor = 0;        // ADR 0422: 0 = never asks; else asks for this percentage in frame-begin
  int asked = 0;
  std::vector<uint32_t> rom_values;   // SEG-152-T018: what the render phase read from the declared ROM range, one entry per render
};
void mod_phase(void *state, const SegaModHost *h) {
  auto *m = static_cast<ModMem *>(state);
  if (h->phase == SEGA_MOD_PHASE_FRAME_BEGIN) {
    ++m->counter;
    if (m->processor != 0U) m->asked = genesis_mod_processor(m->processor);
    h->write(SEGA_GEN_SPACE_M68K_WORK_RAM, 0x100, 4, m->counter);
  }
  if (h->phase == SEGA_MOD_PHASE_RENDER) {   // only attached with a ROM range (see Rig::rom)
    uint32_t v = 0;
    if (h->read(SEGA_GEN_SPACE_M68K_ROM, 0x104, 4, &v) == 0) m->rom_values.push_back(v);
  }
}
int mod_save(void *state, uint8_t *out, uint32_t cap_bytes, uint32_t *len) {
  const auto *m = static_cast<ModMem *>(state);
  if (cap_bytes < 4U) return 1;
  for (unsigned i = 0; i < 4U; ++i) out[i] = static_cast<uint8_t>(m->counter >> (8U * i));
  *len = 4U;
  return 0;
}
int mod_load(void *state, const uint8_t *in, uint32_t len) {
  auto *m = static_cast<ModMem *>(state);
  ++m->loads;
  if (m->refuse_always || len != 4U) return 1;
  if (m->refuse_load) { m->refuse_load = false; return 1; }
  m->counter = static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8U) | (static_cast<uint32_t>(in[2]) << 16U) | (static_cast<uint32_t>(in[3]) << 24U);
  return 0;
}
SegaModProvider make_provider(bool with_state) {
  SegaModProvider p;
  std::memset(&p, 0, sizeof p);
  p.size = sizeof p;
  p.abi_major = SEGA_MOD_ABI_MAJOR;
  p.platform = SEGA_MOD_PLATFORM_GENESIS;
  p.name = "state-mod";
  p.implementation_version = 1;
  p.phase = mod_phase;
  if (with_state) {
    p.save_state = mod_save;
    p.load_state = mod_load;
  }
  return p;
}
const GenesisModRange kRanges[] = {{SEGA_GEN_SPACE_M68K_WORK_RAM, 0x100U, 0x100U, GENESIS_MOD_ACCESS_READ | GENESIS_MOD_ACCESS_WRITE}};

// SEG-152-T018: a synthetic effective-image slice; the declared ROM range [0x104, 0x10C) is materialised from it (project-authored bytes).
const GenesisModRange kRomRanges[] = {{SEGA_GEN_SPACE_M68K_ROM, 0x104U, 8U, GENESIS_MOD_ACCESS_READ}};
const uint8_t kRomBytes[8] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04};

const GenesisModRange kReadRanges[] = {{SEGA_GEN_SPACE_M68K_WORK_RAM, 0x100U, 0x100U, GENESIS_MOD_ACCESS_READ}};

struct Rig {
  std::unique_ptr<GenesisRuntime> rt = std::make_unique<GenesisRuntime>();   // 150 KB: heap, never the Windows 1 MB stack
  std::unique_ptr<GenesisModScheduler> sched = std::make_unique<GenesisModScheduler>();
  ModMem mem;
  SegaModProvider provider;
  GenesisSnapshotModState snap;
  GenesisSnapshotMachine machine;
  GenesisSnapshotIdentity id;
  std::string rejection;
  uint8_t rom_copy[8] = {};
  bool attached = false;
  Rig(uint8_t identity_byte, uint32_t schema, bool state_cap = true, bool write_cap = true, bool rom = false, uint8_t rom_salt = 0, bool players = false) {
    setup(*rt);
    provider = make_provider(state_cap);
    GenesisModConfig c{};
    c.mod_id = "state-mod";
    c.provider = &provider;
    c.provider_state = &mem;
    c.phase_mask = rom ? bit(SEGA_MOD_PHASE_RENDER) : bit(SEGA_MOD_PHASE_FRAME_BEGIN);
    c.required[0] = cap(SEGA_MOD_CAP_MEMORY_READ) | (write_cap ? cap(SEGA_MOD_CAP_MEMORY_WRITE) : 0U) | (state_cap ? cap(SEGA_MOD_CAP_STATE_MOD) : 0U) | (players ? cap(SEGA_MOD_CAP_RENDER_PLAYERS) : 0U);
    c.ranges = rom ? kRomRanges : (write_cap ? kRanges : kReadRanges);
    c.range_count = 1U;
    if (rom) {
      std::memcpy(rom_copy, kRomBytes, sizeof rom_copy);
      rom_copy[7] = static_cast<uint8_t>(rom_copy[7] + rom_salt);
      c.rom_data = rom_copy;
      c.rom_data_bytes = sizeof rom_copy;
    }
    std::memset(c.identity_sha256, identity_byte, 32U);
    c.state_schema = state_cap ? schema : 0U;
    const char *why = "";
    attached = genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) == 0;
    rejection = why;
    genesis_mod_snapshot_state(sched.get(), &snap);
    std::memset(&machine, 0, sizeof machine);
    machine.runtime = rt.get();
    machine.mod = &snap;
    std::memset(&id, 0, sizeof id);
    std::memset(id.source_sha256, 0x5A, 32U);
  }
  ~Rig() { genesis_mod_scheduler_detach(sched.get()); }
};

struct Shot {
  GenesisSnapshotBuffer buf{nullptr, 0};
  ~Shot() { genesis_snapshot_buffer_free(&buf); }
  bool take(Rig &r) { return genesis_snapshot_capture(&r.machine, &r.id, nullptr, &buf) == GENESIS_SNAPSHOT_OK; }
  std::string digest() const {   // the container's own SHA-256 trailer: the "state hash"
    static const char *h = "0123456789abcdef";
    std::string s;
    for (uint32_t i = buf.size - 32U; i < buf.size; ++i) { s += h[buf.data[i] >> 4U]; s += h[buf.data[i] & 15U]; }
    return s;
  }
};

// Recomputes the SHA-256 trailer after a test edits bytes (a crafted but "intact" file: integrity is not authenticity).
void reseal(std::vector<uint8_t> &bytes) {
  GenesisSha256 sha;
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, bytes.data(), static_cast<uint32_t>(bytes.size() - 32U));
  genesis_sha256_final(&sha, bytes.data() + bytes.size() - 32U);
}
uint32_t le32(const uint8_t *b) { return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8U) | (static_cast<uint32_t>(b[2]) << 16U) | (static_cast<uint32_t>(b[3]) << 24U); }
// The MODSTATE section (id 11) of a container: offset and length.
bool find_modstate(const std::vector<uint8_t> &bytes, uint32_t &offset, uint32_t &length) {
  const uint32_t count = le32(bytes.data() + 28);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t *e = bytes.data() + 156U + i * 12U;
    if ((static_cast<uint32_t>(e[0]) | (static_cast<uint32_t>(e[1]) << 8U)) == 11U) { offset = le32(e + 4); length = le32(e + 8); return true; }
  }
  return false;
}
std::string machine_hash(Rig &r) {   // everything restore may change: the container of the machine itself
  Shot s;
  return s.take(r) ? s.digest() : "capture-failed";
}

void round_trip() {
  Rig a(0x11, 7);
  check(a.attached, "the mod attaches with state.mod and a schema: " + a.rejection);
  run_to_frame(*a.rt, 6);
  Shot s1;
  check(s1.take(a), "a modded machine captures");
  GenesisSnapshotInfo info{};
  check(genesis_snapshot_inspect(s1.buf.data, s1.buf.size, &info) == GENESIS_SNAPSHOT_OK && (info.machine_flags & GENESIS_SNAPSHOT_FLAG_MOD) != 0U, "the container is flagged as carrying mod state");
  const uint32_t counter_at_save = a.mem.counter;
  {   // ADR 0417: the rewind history takes the same container without its digest and seals an entry when it is needed
    Shot lazy;
    check(genesis_snapshot_capture_unsealed(&a.machine, &a.id, nullptr, &lazy.buf) == GENESIS_SNAPSHOT_OK && lazy.buf.size == s1.buf.size, "an unsealed capture has the same size");
    check(genesis_snapshot_inspect(lazy.buf.data, lazy.buf.size, &info) != GENESIS_SNAPSHOT_OK &&
              genesis_snapshot_restore(&a.machine, &a.id, lazy.buf.data, lazy.buf.size) != GENESIS_SNAPSHOT_OK,
          "an unsealed container is refused everywhere");
    check(genesis_snapshot_inspect_unsealed(lazy.buf.data, lazy.buf.size, &info) == GENESIS_SNAPSHOT_OK && (info.machine_flags & GENESIS_SNAPSHOT_FLAG_MOD) != 0U,
          "its header can be read");
    genesis_snapshot_seal(&lazy.buf);
    check(std::memcmp(lazy.buf.data, s1.buf.data, s1.buf.size) == 0, "sealed, it is the ordinary container byte for byte");
    check(genesis_snapshot_inspect(s1.buf.data, s1.buf.size, &info) == GENESIS_SNAPSHOT_OK, "the ordinary container reads back");
  }
  check(counter_at_save >= 6U, "the mod advanced its own state (" + std::to_string(counter_at_save) + ")");
  run_to_frame(*a.rt, 14);
  Shot straight;
  check(straight.take(a), "capture at frame 14 (straight)");
  check(a.mem.counter > counter_at_save, "the mod state changed after the save");
  check(genesis_snapshot_restore(&a.machine, &a.id, s1.buf.data, s1.buf.size) == GENESIS_SNAPSHOT_OK, "restore of the saved state");
  check(a.mem.counter == counter_at_save, "the mod's own blob came back");
  Shot s1b;
  check(s1b.take(a) && s1b.digest() == s1.digest() && s1b.buf.size == s1.buf.size, "save, run, restore => the identical state hash including the mod state");
  run_to_frame(*a.rt, 14);
  Shot again;
  check(again.take(a) && again.digest() == straight.digest(), "restore then run reproduces the straight run's state hash at the same frame");
  uint8_t w1[32], w2[32];
  genesis_mod_write_log_digest(a.sched.get(), w1);
  Rig b(0x11, 7);
  run_to_frame(*b.rt, 14);
  genesis_mod_write_log_digest(b.sched.get(), w2);
  check(std::memcmp(w1, w2, 32U) == 0 && a.sched->write_total == b.sched->write_total, "the replay witness (write digest) continues exactly across a restore");

  // a state restores into a FRESH machine of the same mod (a new process): same hash afterwards
  Rig c(0x11, 7);
  check(genesis_snapshot_restore(&c.machine, &c.id, s1.buf.data, s1.buf.size) == GENESIS_SNAPSHOT_OK && c.mem.counter == counter_at_save, "restore into a fresh machine of the same mod");
  Shot s1c;
  check(s1c.take(c) && s1c.digest() == s1.digest(), "the fresh machine hashes identically after the restore");
}

void identity_and_schema() {
  Rig a(0x11, 7);
  run_to_frame(*a.rt, 5);
  Shot s;
  check(s.take(a), "capture");
  const std::string before_hash = machine_hash(a);
  struct Other { const char *what; uint8_t identity; uint32_t schema; GenesisSnapshotStatus want; };
  const Other others[] = {{"another mod identity", 0x22, 7, GENESIS_SNAPSHOT_MOD_MISMATCH}, {"another state schema", 0x11, 8, GENESIS_SNAPSHOT_MOD_MISMATCH}};
  for (const Other &o : others) {
    Rig b(o.identity, o.schema);
    run_to_frame(*b.rt, 3);
    const std::string hb = machine_hash(b);
    const uint32_t counter = b.mem.counter;
    const GenesisSnapshotStatus st = genesis_snapshot_restore(&b.machine, &b.id, s.buf.data, s.buf.size);
    check(st == o.want, std::string("restore with ") + o.what + " is refused with E_STATE_MOD_MISMATCH (got " + std::to_string(st) + ")");
    check(std::strstr(genesis_snapshot_status_text(st), "E_STATE_MOD_MISMATCH") != nullptr, "the diagnostic is stable text");
    check(machine_hash(b) == hb && b.mem.counter == counter && b.mem.loads == 0U, std::string("the machine is unchanged and the mod's load was never called (") + o.what + ")");
    check(genesis_snapshot_validate(&b.machine, &b.id, s.buf.data, s.buf.size, nullptr) == o.want, std::string("validate agrees (") + o.what + ")");
  }
  // a modless build refuses a modded state, and a modded build refuses a vanilla state
  {
    Rig v(0x11, 7);
    GenesisSnapshotMachine plain{};
    plain.runtime = v.rt.get();
    genesis_mod_scheduler_detach(v.sched.get());
    check(genesis_snapshot_restore(&plain, &v.id, s.buf.data, s.buf.size) == GENESIS_SNAPSHOT_MOD_MISMATCH, "a build without the mod refuses a modded state");
    Shot vanilla;
    check(genesis_snapshot_capture(&plain, &v.id, nullptr, &vanilla.buf) == GENESIS_SNAPSHOT_OK, "a build without mods captures a vanilla container");
    GenesisSnapshotInfo vi{};
    check(genesis_snapshot_inspect(vanilla.buf.data, vanilla.buf.size, &vi) == GENESIS_SNAPSHOT_OK && (vi.machine_flags & GENESIS_SNAPSHOT_FLAG_MOD) == 0U, "the vanilla container carries no MODSTATE");
    check(genesis_snapshot_restore(&a.machine, &a.id, vanilla.buf.data, vanilla.buf.size) == GENESIS_SNAPSHOT_MOD_MISMATCH, "a modded build refuses a vanilla state");
  }
  check(machine_hash(a) == before_hash, "the modded machine is unchanged by every refusal");
  // other execution compatibility: different declared ranges are another build
  {
    Rig d(0x11, 7);
    d.snap.compat[0] ^= 1U;   // a different capability/phase/range declaration (the compat digest is part of the fingerprint and of the section)
    check(genesis_snapshot_restore(&d.machine, &d.id, s.buf.data, s.buf.size) == GENESIS_SNAPSHOT_MOD_MISMATCH, "a different compatibility digest (capabilities, phases, ranges, hooks) is E_STATE_MOD_MISMATCH");
  }
}

void unavailable_and_disabled() {
  Rig nostate(0x11, 0, false, true);   // memory.write without state.mod: guest-affecting without state
  check(nostate.attached, "a guest-affecting mod without state.mod still attaches (it just cannot be saved)");
  run_to_frame(*nostate.rt, 2);
  Shot s;
  GenesisSnapshotBuffer b{nullptr, 0};
  const GenesisSnapshotStatus st = genesis_snapshot_capture(&nostate.machine, &nostate.id, nullptr, &b);
  check(st == GENESIS_SNAPSHOT_MOD_UNAVAILABLE && b.data == nullptr, "capture refuses with E_STATE_UNAVAILABLE");
  check(std::strstr(genesis_snapshot_status_text(st), "E_STATE_UNAVAILABLE") != nullptr, "stable text");

  // a read-only mod needs no state.mod and saves its flags
  Rig ro(0x33, 0, false, false);
  check(ro.attached, "read-only mod attaches");
  run_to_frame(*ro.rt, 4);
  Shot sro;
  check(sro.take(ro), "a read-only mod without state.mod captures (its disabled flag is its state)");

  // a faulted (disabled) mod round-trips as disabled, with its diagnostic
  Rig f(0x11, 7);
  run_to_frame(*f.rt, 3);
  f.provider.phase = [](void *, const SegaModHost *h) { uint32_t v = 0; h->read(SEGA_GEN_SPACE_M68K_WORK_RAM, 0x800, 1, &v); };   // outside every declared range: a fault
  run_to_frame(*f.rt, 6);
  check(f.sched->disabled == 1U && f.sched->fault.faulted == 1U, "the induced violation disabled the mod");
  Shot fs;
  check(fs.take(f), "a disabled mod captures");
  Rig g(0x11, 7);
  run_to_frame(*g.rt, 2);
  check(genesis_snapshot_restore(&g.machine, &g.id, fs.buf.data, fs.buf.size) == GENESIS_SNAPSHOT_OK, "restore of a disabled-mod state");
  check(g.sched->disabled == 1U && g.sched->fault.faulted == 1U && std::strcmp(g.sched->fault.text, f.sched->fault.text) == 0 && std::strcmp(g.sched->fault.cause, "range") == 0,
        "disabled flag and stable E_MOD_FAULT diagnostic are restored");
  const uint32_t counter = g.mem.counter;
  run_to_frame(*g.rt, 9);
  check(g.mem.counter == counter, "a restored-disabled mod is inert");
  Shot gs;
  check(gs.take(g), "recapture");
}

// Edit the MODSTATE body of a valid container, reseal, and require the stable refusal with the machine untouched.
void malformed_and_rejected() {
  Rig a(0x11, 7);
  run_to_frame(*a.rt, 5);
  Shot s;
  check(s.take(a), "capture");
  std::vector<uint8_t> good(s.buf.data, s.buf.data + s.buf.size);
  uint32_t off = 0, len = 0;
  check(find_modstate(good, off, len) && len > 76U, "the container has a MODSTATE section");
  const std::string hash = machine_hash(a);
  const uint32_t counter = a.mem.counter;
  struct Edit { const char *what; uint32_t at; uint8_t value; };
  const Edit edits[] = {
      {"disabled flag without a fault", 76U + 0U, 1U},   {"started flag out of range", 76U + 1U, 7U},         {"pad latch without an input mod", 76U + 3U, 1U},
      {"hook skip bit out of range", 76U + 12U + 8U + 16U + 32U, 0xF0U},
  };
  for (const Edit &e : edits) {
    std::vector<uint8_t> bad = good;
    bad[off + e.at] = e.value;
    reseal(bad);
    const GenesisSnapshotStatus st = genesis_snapshot_restore(&a.machine, &a.id, bad.data(), bad.size());
    check(st == GENESIS_SNAPSHOT_MOD_REJECTED, std::string("crafted state (") + e.what + ") is refused with E_STATE_MOD_REJECTED, got " + std::to_string(st));
    check(machine_hash(a) == hash && a.mem.counter == counter, std::string("machine unchanged after (") + e.what + ")");
  }
  {   // a body whose declared blob length lies
    std::vector<uint8_t> bad = good;
    bad[off + len - 8U] = 0x03U;   // blob_len u32 (4 bytes) sits right before the 4 blob bytes: make it 3
    reseal(bad);
    check(genesis_snapshot_restore(&a.machine, &a.id, bad.data(), bad.size()) == GENESIS_SNAPSHOT_MOD_REJECTED && machine_hash(a) == hash, "a blob length that disagrees with the section is refused");
  }
  {   // truncated section body (declared length shrinks by moving the trailer): the container itself rejects it
    std::vector<uint8_t> bad = good;
    bad.erase(bad.begin() + off + len - 1U);
    reseal(bad);
    check(genesis_snapshot_restore(&a.machine, &a.id, bad.data(), bad.size()) != GENESIS_SNAPSHOT_OK && machine_hash(a) == hash, "a truncated container is refused");
  }
  {   // a flipped payload byte without resealing: integrity
    std::vector<uint8_t> bad = good;
    bad[off + len - 2U] ^= 1U;
    check(genesis_snapshot_restore(&a.machine, &a.id, bad.data(), bad.size()) == GENESIS_SNAPSHOT_INTEGRITY, "a corrupted MODSTATE byte fails the integrity digest");
  }
  {   // the mod refuses its own state: nothing of the guest changes, the previous mod state is put back
    a.mem.refuse_load = true;
    run_to_frame(*a.rt, 9);
    const std::string h2 = machine_hash(a);
    const uint32_t counter2 = a.mem.counter;
    check(genesis_snapshot_restore(&a.machine, &a.id, s.buf.data, s.buf.size) == GENESIS_SNAPSHOT_MOD_REJECTED, "a mod that refuses its blob makes the whole restore E_STATE_MOD_REJECTED");
    check(machine_hash(a) == h2 && a.mem.counter == counter2 && a.sched->disabled == 0U, "guest and mod state are unchanged after the mod's refusal (the previous state was put back)");
    // a mod that cannot take even its previous state back is disabled (cause `state`); the guest is still untouched
    a.mem.refuse_always = true;
    const uint64_t frame = a.rt->virtual_frame_count;
    uint8_t ram_before[65536];
    std::memcpy(ram_before, a.rt->work_ram, sizeof ram_before);
    check(genesis_snapshot_restore(&a.machine, &a.id, s.buf.data, s.buf.size) == GENESIS_SNAPSHOT_MOD_REJECTED, "the refusal still rejects the restore");
    check(a.sched->disabled == 1U && std::strcmp(a.sched->fault.cause, "state") == 0 && a.rt->virtual_frame_count == frame && std::memcmp(ram_before, a.rt->work_ram, sizeof ram_before) == 0,
          "the untrustworthy mod is disabled (E_MOD_FAULT cause=state) and no guest memory or clock changed");
    a.mem.refuse_always = false;
  }
}

void hook_frames_round_trip() {
  static const GenesisHookSiteInfo sites[2] = {
      {0x400U, "a", GENESIS_HOOK_MODE_BEFORE, 0U, 0U, 0U, 0U, 0U},
      {0x500U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U},
  };
  static const GenesisModHookBinding bindings[1] = {{"b", 1U}};
  auto rt = std::make_unique<GenesisRuntime>();
  auto sched = std::make_unique<GenesisModScheduler>();
  setup(*rt);
  ModMem mem;
  SegaModProvider p = make_provider(true);
  p.hook = [](void *, const SegaModHost *, uint32_t) { return 0; };
  GenesisModConfig c{};
  c.mod_id = "hook-state";
  c.provider = &p;
  c.provider_state = &mem;
  c.phase_mask = bit(SEGA_MOD_PHASE_HOOK_EXIT);
  c.required[0] = cap(SEGA_MOD_CAP_HOOK_FUNCTION) | cap(SEGA_MOD_CAP_STATE_MOD);
  c.state_schema = 1U;
  c.hooks = bindings;
  c.hook_count = 1U;
  c.sites = sites;
  c.site_count = 2U;
  const char *why = "";
  check(genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) == 0, std::string("hook mod attaches: ") + why);
  GenesisSnapshotModState snap;
  genesis_mod_snapshot_state(sched.get(), &snap);
  GenesisSnapshotMachine m{};
  m.runtime = rt.get();
  m.mod = &snap;
  GenesisSnapshotIdentity id{};
  sched->function_hooks.depth = 2U;
  sched->function_hooks.frames[0] = {&sites[1], 0x1234U, 0xFFFE00U};
  sched->function_hooks.frames[1] = {&sites[1], 0x2345U, 0xFFFD00U};
  sched->function_hooks.abandoned = 3U;
  GenesisSnapshotBuffer buf{nullptr, 0};
  check(genesis_snapshot_capture(&m, &id, nullptr, &buf) == GENESIS_SNAPSHOT_OK, "a state with two hook frames in flight captures");
  sched->function_hooks.depth = 0U;
  sched->function_hooks.abandoned = 0U;
  check(genesis_snapshot_restore(&m, &id, buf.data, buf.size) == GENESIS_SNAPSHOT_OK, "and restores");
  check(sched->function_hooks.depth == 2U && sched->function_hooks.frames[1].site == &sites[1] && sched->function_hooks.frames[1].return_pc == 0x2345U &&
            sched->function_hooks.frames[0].entry_sp == 0xFFFE00U && sched->function_hooks.abandoned == 3U,
        "the pending exits (site by index, return pc, entry SP) and counters are restored");
  genesis_snapshot_buffer_free(&buf);
  // a site table that is not available cannot carry a frame: fail closed
  sched->config.site_count = 0U;
  sched->function_hooks.depth = 1U;
  check(genesis_snapshot_capture(&m, &id, nullptr, &buf) == GENESIS_SNAPSHOT_NOT_CAPTURABLE, "a frame in flight without a site table is not capturable");
  sched->function_hooks.depth = 0U;
  genesis_mod_scheduler_detach(sched.get());
}


// ---- the generated hook site table: bounded, pointer-equality indexed, and part of the compatibility identity ----
struct HookRig {
  std::unique_ptr<GenesisRuntime> rt = std::make_unique<GenesisRuntime>();
  std::unique_ptr<GenesisModScheduler> sched = std::make_unique<GenesisModScheduler>();
  ModMem mem;
  SegaModProvider p = make_provider(true);
  GenesisSnapshotModState snap{};
  GenesisSnapshotMachine m{};
  GenesisSnapshotIdentity id{};
  std::string why;
  bool ok = false;
  HookRig(const GenesisHookSiteInfo *sites, uint32_t count) {
    static const GenesisModHookBinding bindings[1] = {{"b", 1U}};
    setup(*rt);
    p.hook = [](void *, const SegaModHost *, uint32_t) { return 0; };
    GenesisModConfig c{};
    c.mod_id = "hook-state";
    c.provider = &p;
    c.provider_state = &mem;
    c.phase_mask = bit(SEGA_MOD_PHASE_HOOK_EXIT);
    c.required[0] = cap(SEGA_MOD_CAP_HOOK_FUNCTION) | cap(SEGA_MOD_CAP_STATE_MOD);
    c.state_schema = 1U;
    c.hooks = bindings;
    c.hook_count = 1U;
    c.sites = sites;
    c.site_count = count;
    const char *w = "";
    ok = genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &w) == 0;
    why = w;
    genesis_mod_snapshot_state(sched.get(), &snap);
    m.runtime = rt.get();
    m.mod = &snap;
  }
  ~HookRig() { genesis_mod_scheduler_detach(sched.get()); }
};

void hook_table_bounds_and_identity() {
  static GenesisHookSiteInfo table[2] = {{0x400U, "a", GENESIS_HOOK_MODE_BEFORE, 0U, 0U, 0U, 0U, 0U}, {0x500U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}};
  static GenesisHookSiteInfo changed[2] = {{0x400U, "a", GENESIS_HOOK_MODE_BEFORE, 0U, 0U, 0U, 0U, 0U}, {0x504U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}};   // same binding names, another entry
  static GenesisHookSiteInfo big[GENESIS_MOD_HOOKS_MAX + 1U];
  static GenesisHookSiteInfo other[2] = {{0x400U, "a", GENESIS_HOOK_MODE_BEFORE, 0U, 0U, 0U, 0U, 0U}, {0x500U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}};   // equal contents, a different object
  for (uint32_t i = 0; i < GENESIS_MOD_HOOKS_MAX + 1U; ++i) { big[i] = {0x1000U + 4U * i, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}; }
  { HookRig r(big, GENESIS_MOD_HOOKS_MAX + 1U); check(!r.ok && r.why == "E_HOOK_BINDING", "a site table above the static hook limit is E_HOOK_BINDING: " + r.why); }
  { HookRig r(nullptr, 2U); check(!r.ok && r.why == "E_HOOK_BINDING", "a nonzero site count with a null table is E_HOOK_BINDING: " + r.why); }
  {
    HookRig r(big, GENESIS_MOD_HOOKS_MAX);
    check(r.ok, "a table of exactly the maximum size attaches: " + r.why);
    r.sched->function_hooks.depth = 1U;
    r.sched->function_hooks.frames[0] = {&big[GENESIS_MOD_HOOKS_MAX - 1U], 0x10U, 0xFFFE00U};
    GenesisSnapshotBuffer b{nullptr, 0};
    check(genesis_snapshot_capture(&r.m, &r.id, nullptr, &b) == GENESIS_SNAPSHOT_OK, "a frame on the last site of a maximum table captures");
    r.sched->function_hooks.depth = 0U;
    check(genesis_snapshot_restore(&r.m, &r.id, b.data, b.size) == GENESIS_SNAPSHOT_OK && r.sched->function_hooks.frames[0].site == &big[GENESIS_MOD_HOOKS_MAX - 1U], "and restores onto the same site");
    genesis_snapshot_buffer_free(&b);
  }
  HookRig a(table, 2U);
  check(a.ok, "hook rig attaches");
  // a frame whose site is not an element of THIS table (an unrelated table with equal contents) is not capturable, whatever its address compares like
  a.sched->function_hooks.depth = 1U;
  a.sched->function_hooks.frames[0] = {&other[1], 0x1234U, 0xFFFE00U};
  GenesisSnapshotBuffer b{nullptr, 0};
  check(genesis_snapshot_capture(&a.m, &a.id, nullptr, &b) == GENESIS_SNAPSHOT_NOT_CAPTURABLE && b.data == nullptr, "a frame pointing into an unrelated table is NOT_CAPTURABLE and yields no buffer");
  a.sched->function_hooks.frames[0] = {&table[1], 0x1234U, 0xFFFE00U};
  check(genesis_snapshot_capture(&a.m, &a.id, nullptr, &b) == GENESIS_SNAPSHOT_OK, "a frame pointing into the table captures");
  const std::vector<uint8_t> good(b.data, b.data + b.size);
  genesis_snapshot_buffer_free(&b);
  // a restored frame with an out-of-range (or non-`after`) site index is refused and nothing changes
  uint32_t off = 0, len = 0;
  check(find_modstate(good, off, len), "MODSTATE found");
  uint32_t at = 0;
  for (uint32_t k = off + 76U; k + 8U <= off + len; ++k)
    if (le32(good.data() + k) == 1U && le32(good.data() + k + 4U) == 0x1234U) { at = k; break; }
  check(at != 0U, "the saved frame (index 1, return pc 0x1234) was located");
  for (const uint32_t bad_index : {2U, 64U, 0xFFFFFFFFU, 0U}) {   // 0 is site "a": a `before` site never keeps a frame
    std::vector<uint8_t> bad = good;
    for (unsigned i = 0; i < 4U; ++i) bad[at + i] = static_cast<uint8_t>(bad_index >> (8U * i));
    reseal(bad);
    a.sched->function_hooks.depth = 0U;
    check(genesis_snapshot_restore(&a.m, &a.id, bad.data(), bad.size()) == GENESIS_SNAPSHOT_MOD_REJECTED && a.sched->function_hooks.depth == 0U, "a restored frame with site index " + std::to_string(bad_index) + " is refused");
  }
  // the same binding names over a DIFFERENT generated table cannot reinterpret saved frames
  HookRig c(changed, 2U);
  check(c.ok && std::memcmp(c.snap.compat, a.snap.compat, 32U) != 0, "another site table (same binding names) has another compatibility digest");
  check(genesis_snapshot_restore(&c.m, &c.id, good.data(), good.size()) == GENESIS_SNAPSHOT_MOD_MISMATCH && c.sched->function_hooks.depth == 0U, "an old state with hook frames cannot restore over a changed site table (E_STATE_MOD_MISMATCH)");
  HookRig same(other, 2U);
  check(same.ok && std::memcmp(same.snap.compat, a.snap.compat, 32U) == 0, "an identical table in another object has the same digest (canonical, no addresses)");
  check(genesis_snapshot_restore(&same.m, &same.id, good.data(), good.size()) == GENESIS_SNAPSHOT_OK && same.sched->function_hooks.frames[0].site == &other[1], "and it restores onto that table's site");
  // no site table at all, with a frame pending
  HookRig none(nullptr, 0U);
  none.sched->function_hooks.depth = 1U;
  none.sched->function_hooks.frames[0] = {&table[1], 1U, 2U};
  check(genesis_snapshot_capture(&none.m, &none.id, nullptr, &b) == GENESIS_SNAPSHOT_NOT_CAPTURABLE, "a pending frame without a site table is NOT_CAPTURABLE");
  none.sched->function_hooks.depth = 0U;
}

// ---- rewind through the viewer state service (the SEG-131 engine) ----
struct RewindHost {
  int restored = 0;
};
void after_restore(void *ctx) { ++static_cast<RewindHost *>(ctx)->restored; }

void rewind_through_a_mod_state_change() {
  Rig a(0x11, 7);
  RewindHost host;
  GenesisViewerStateConfig cfg{};
  cfg.machine = a.machine;
  cfg.identity = a.id;
  cfg.state_dir = nullptr;
  cfg.unavailable_reason = nullptr;
  cfg.after_restore = after_restore;
  cfg.after_restore_context = &host;
  cfg.rewind_budget_bytes = 8U * 1024U * 1024U;
  cfg.rewind_interval_ms = 100U;   // guest time
  cfg.rewind_target_ms = 60000U;
  GenesisViewerState *vs = genesis_viewer_state_create(&cfg);
  check(vs != nullptr, "the viewer state service is created for a modded machine");
  if (vs == nullptr) return;
  SvStateProvider prov{};
  genesis_viewer_state_provider(vs, &prov);
  // 12 frames at ~16.7 ms: a moment about every 6 frames; the mod counter differs in each
  std::vector<uint32_t> counters_at_capture;
  std::vector<std::string> hashes;
  uint64_t last_captures = 0;
  for (uint64_t frame = 1; frame <= 30; ++frame) {
    run_to_frame(*a.rt, frame);
    genesis_viewer_state_after_slice(vs);
    GenesisViewerStateStats st{};
    genesis_viewer_state_stats(vs, &st);
    if (st.captures != last_captures) {
      last_captures = st.captures;
      counters_at_capture.push_back(a.mem.counter);
      hashes.push_back(machine_hash(a));
    }
  }
  const int count = prov.history_count(prov.ctx);
  check(count >= 3 && static_cast<size_t>(count) == counters_at_capture.size(), "rewind recorded several moments with different mod state (" + std::to_string(count) + ")");
  if (count < 3) { genesis_viewer_state_destroy(vs); return; }
  check(counters_at_capture.front() != counters_at_capture.back(), "the mod state differs between the first and the last moment");
  const std::string live_before = machine_hash(a);
  const int pick = 1;   // a middle moment: both older and newer moments exist
  char err[96] = "";
  check(prov.restore_entry(prov.ctx, pick, err, sizeof err) == 0, std::string("rewind restore: ") + err);
  check(a.mem.counter == counters_at_capture[static_cast<size_t>(pick)], "rewind restored the mod's own state exactly (" + std::to_string(a.mem.counter) + " == " + std::to_string(counters_at_capture[static_cast<size_t>(pick)]) + ")");
  check(machine_hash(a) == hashes[static_cast<size_t>(pick)], "the whole machine (guest + mod) hashes exactly as it did at that moment");
  check(host.restored == 1 && machine_hash(a) != live_before, "the after-restore hook ran and the present moved");
  check(prov.history_count(prov.ctx) == pick + 1, "the resumed future is a new history branch");
  // the resumed future from the rewound moment is the straight future: run on and compare with an unrewound twin at the same frame
  const uint64_t resume_frame = a.rt->virtual_frame_count;
  Rig twin(0x11, 7);
  run_to_frame(*twin.rt, resume_frame + 4U);
  run_to_frame(*a.rt, resume_frame + 4U);
  check(a.mem.counter == twin.mem.counter, "after rewinding, the mod continues exactly as the straight run does");
  genesis_viewer_state_destroy(vs);
}

// SEG-152-T018 (ADR 0321): the ROM-read service is derived from the build-materialised bytes, not from snapshot data, so a real restore and a real rewind change neither the values nor the compatibility identity.
void rom_read_survives_restore_and_rewind() {
  Rig a(0x11, 7, true, false, true);
  check(a.attached, "a mod with a ROM range and state.mod attaches: " + a.rejection);
  if (!a.attached) return;
  uint8_t compat0[32];
  std::memcpy(compat0, a.snap.compat, 32U);
  run_to_frame(*a.rt, 8);
  check(a.mem.rom_values.size() >= 7U, "the render phase read the ROM range every frame");
  bool all_same = true;
  for (uint32_t v : a.mem.rom_values) all_same = all_same && v == 0xDEADBEEFU;
  check(all_same, "the ROM reads return the materialised bytes, big-endian");
  Shot s1;
  check(s1.take(a), "capture with a ROM-reading mod");
  run_to_frame(*a.rt, 14);
  check(genesis_snapshot_restore(&a.machine, &a.id, s1.buf.data, s1.buf.size) == GENESIS_SNAPSHOT_OK, "restore of a ROM-reading mod's state");
  GenesisSnapshotModState after{};
  genesis_mod_snapshot_state(a.sched.get(), &after);
  check(std::memcmp(after.compat, compat0, 32U) == 0, "the compatibility identity is identical after the restore");
  const std::size_t before_run = a.mem.rom_values.size();
  run_to_frame(*a.rt, a.rt->virtual_frame_count + 3U);
  bool again_same = a.mem.rom_values.size() > before_run;
  for (std::size_t i = before_run; i < a.mem.rom_values.size(); ++i) again_same = again_same && a.mem.rom_values[i] == 0xDEADBEEFU;
  check(again_same, "the ROM reads after the restore return the same values");

  // a different effective image: a different compatibility digest, so the state is refused (E_STATE_MOD_MISMATCH) rather than replayed over other bytes
  {
    Rig other(0x11, 7, true, false, true, 1U);
    check(other.attached && std::memcmp(other.snap.compat, compat0, 32U) != 0, "a different effective image has a different compatibility digest");
    check(genesis_snapshot_restore(&other.machine, &other.id, s1.buf.data, s1.buf.size) == GENESIS_SNAPSHOT_MOD_MISMATCH, "a state of another effective image is refused (E_STATE_MOD_MISMATCH)");
  }

  // the real rewind path
  Rig r(0x11, 7, true, false, true);
  RewindHost host;
  GenesisViewerStateConfig cfg{};
  cfg.machine = r.machine;
  cfg.identity = r.id;
  cfg.after_restore = after_restore;
  cfg.after_restore_context = &host;
  cfg.rewind_budget_bytes = 8U * 1024U * 1024U;
  cfg.rewind_interval_ms = 100U;
  cfg.rewind_target_ms = 60000U;
  GenesisViewerState *vs = genesis_viewer_state_create(&cfg);
  check(vs != nullptr, "the viewer state service is created for a ROM-reading mod");
  if (vs == nullptr) return;
  SvStateProvider prov{};
  genesis_viewer_state_provider(vs, &prov);
  for (uint64_t frame = 1; frame <= 30; ++frame) {
    run_to_frame(*r.rt, frame);
    genesis_viewer_state_after_slice(vs);
  }
  check(prov.history_count(prov.ctx) >= 3, "rewind recorded several moments of a ROM-reading mod");
  char err[96] = "";
  check(prov.restore_entry(prov.ctx, 1, err, sizeof err) == 0, std::string("rewind restore of a ROM-reading mod: ") + err);
  GenesisSnapshotModState rw{};
  genesis_mod_snapshot_state(r.sched.get(), &rw);
  check(std::memcmp(rw.compat, compat0, 32U) == 0, "the compatibility identity is identical after the rewind");
  const std::size_t n0 = r.mem.rom_values.size();
  run_to_frame(*r.rt, r.rt->virtual_frame_count + 3U);
  bool rw_same = r.mem.rom_values.size() > n0;
  for (std::size_t i = n0; i < r.mem.rom_values.size(); ++i) rw_same = rw_same && r.mem.rom_values[i] == 0xDEADBEEFU;
  check(rw_same, "the ROM reads after the rewind return the same values");
  genesis_viewer_state_destroy(vs);
}

// ADR 0414: a newer version of a mod takes over the states of the version it was updated from.
void carried_states() {
  const auto version = [](Rig &r, uint8_t identity, uint8_t image) {
    std::memset(r.id.variant_sha256, identity, 32U);
    std::memset(r.id.source_sha256, image, 32U);
  };
  const uint8_t from[2][32] = {{0x99}, {}};
  uint8_t older[2][32];
  std::memcpy(older, from, sizeof older);
  std::memset(older[1], 0x11, 32U);
  Rig a(0x11, 7);
  version(a, 0x11, 0x5A);
  run_to_frame(*a.rt, 6);
  Shot s;
  check(s.take(a), "the older version saves");
  const std::vector<uint8_t> file(s.buf.data, s.buf.data + s.buf.size);

  Rig b(0x22, 7);
  version(b, 0x22, 0x5B);
  b.snap.compat[3] ^= 1U;   // the newer version was declared differently as well
  run_to_frame(*b.rt, 2);
  check(genesis_snapshot_restore(&b.machine, &b.id, file.data(), file.size()) == GENESIS_SNAPSHOT_WRONG_CARTRIDGE, "without the list the state of another version stays refused");
  GenesisSnapshotBuffer copy{nullptr, 0};
  check(genesis_snapshot_adopt(&b.machine, &b.id, older, 1U, file.data(), file.size(), &copy) == GENESIS_SNAPSHOT_OK && copy.data == nullptr, "a version that is not in the list is not adopted");
  check(genesis_snapshot_adopt(&b.machine, &b.id, older, 2U, file.data(), file.size(), &copy) == GENESIS_SNAPSHOT_OK && copy.data != nullptr, "a listed version is adopted");
  check(std::memcmp(s.buf.data, file.data(), file.size()) == 0, "the given bytes are not changed");
  check(copy.data != nullptr && genesis_snapshot_restore(&b.machine, &b.id, copy.data, copy.size) == GENESIS_SNAPSHOT_OK && b.mem.counter == a.mem.counter &&
            b.rt->virtual_frame_count == a.rt->virtual_frame_count && std::memcmp(b.rt->work_ram, a.rt->work_ram, sizeof a.rt->work_ram) == 0,
        "the newer version continues from it, the mod's own data included");
  Shot resaved;
  check(resaved.take(b) && resaved.buf.size == copy.size && std::memcmp(resaved.buf.data, copy.data, copy.size) == 0, "and its own state of that moment is the same bytes");
  GenesisSnapshotBuffer own{nullptr, 0};
  check(genesis_snapshot_adopt(&b.machine, &b.id, older, 2U, copy.data, copy.size, &own) == GENESIS_SNAPSHOT_OK && own.data == nullptr, "a state of this version is used as it is");
  genesis_snapshot_buffer_free(&copy);

  const auto refused = [&](Rig &r, const std::vector<uint8_t> &bytes, const std::string &what) {
    GenesisSnapshotBuffer out{nullptr, 0};
    check(genesis_snapshot_adopt(&r.machine, &r.id, older, 2U, bytes.data(), bytes.size(), &out) == GENESIS_SNAPSHOT_OLDER_VERSION && out.data == nullptr, what);
    genesis_snapshot_buffer_free(&out);
  };
  Rig schema(0x22, 8);
  version(schema, 0x22, 0x5B);
  refused(schema, file, "another declared state schema is refused");
  Rig region(0x22, 7);
  version(region, 0x22, 0x5B);
  region.rt->region_profile ^= 1U;
  refused(region, file, "another region is refused");
  Rig rigid(0x22, 7);
  version(rigid, 0x22, 0x5B);
  rigid.snap.compat[0] ^= 1U;
  rigid.snap.portable = nullptr;
  refused(rigid, file, "a codec that cannot tell refuses another configuration");
  std::vector<uint8_t> lying = file;   // the header and the mod section name different versions
  uint32_t off = 0, len = 0;
  check(find_modstate(lying, off, len), "MODSTATE found");
  lying[off + 4U] ^= 1U;
  reseal(lying);
  refused(b, lying, "a state that contradicts itself is refused");
  std::vector<uint8_t> damaged = file;
  damaged[200] ^= 1U;
  check(genesis_snapshot_adopt(&b.machine, &b.id, older, 2U, damaged.data(), damaged.size(), &copy) == GENESIS_SNAPSHOT_OK && copy.data == nullptr, "a damaged file is left to the ordinary refusal");

  // a frame of a hooked function in flight names a site of the older program: only an unchanged hook table takes it
  static GenesisHookSiteInfo table[1] = {{0x500U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}}, moved[1] = {{0x504U, "b", GENESIS_HOOK_MODE_AFTER, 0U, 0U, 0U, 0U, 0U}};
  for (const bool pending : {false, true}) {
    HookRig h(table, 1U), same(table, 1U), other(moved, 1U);
    std::memset(h.id.variant_sha256, 0x11, 32U);
    std::memset(h.snap.identity, 0x11, 32U);
    std::memset(same.id.variant_sha256, 0x22, 32U);
    std::memset(other.id.variant_sha256, 0x22, 32U);
    if (pending) { h.sched->function_hooks.depth = 1U; h.sched->function_hooks.frames[0] = {&table[0], 0x1234U, 0xFFFE00U}; }
    GenesisSnapshotBuffer hooked{nullptr, 0};
    check(genesis_snapshot_capture(&h.m, &h.id, nullptr, &hooked) == GENESIS_SNAPSHOT_OK, "a hook mod saves");
    check(genesis_snapshot_adopt(&same.m, &same.id, older, 2U, hooked.data, hooked.size, &copy) == GENESIS_SNAPSHOT_OK && copy.data != nullptr &&
              genesis_snapshot_restore(&same.m, &same.id, copy.data, copy.size) == GENESIS_SNAPSHOT_OK, "an unchanged hook table takes every state");
    genesis_snapshot_buffer_free(&copy);
    const GenesisSnapshotStatus st = genesis_snapshot_adopt(&other.m, &other.id, older, 2U, hooked.data, hooked.size, &copy);
    check(st == (pending ? GENESIS_SNAPSHOT_OLDER_VERSION : GENESIS_SNAPSHOT_OK), "a changed hook table takes a state only while no hooked function is running");
    genesis_snapshot_buffer_free(&copy);
    genesis_snapshot_buffer_free(&hooked);
  }

  // the viewer: the list beside the slot files decides, and the files stay as they are
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("segarecomp-carried-" + std::to_string(std::random_device{}()));
  fs::create_directories(dir);
  const auto write = [&](const char *name, const std::string &text) { std::ofstream(dir / name, std::ios::binary) << text; };
  const auto read = [&](const char *name) { std::ifstream in(dir / name, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
  const std::string bytes(file.begin(), file.end());
  write("slot-1.sgstate", bytes);
  const auto slot = [&](Rig &r, SvStateSlotInfo &info, bool load) {
    GenesisViewerStateConfig cfg{};
    cfg.machine = r.machine;
    cfg.identity = r.id;
    const std::string path = dir.string();
    cfg.state_dir = path.c_str();
    GenesisViewerState *vs = genesis_viewer_state_create(&cfg);
    SvStateProvider prov{};
    genesis_viewer_state_provider(vs, &prov);
    char err[96] = "";
    prov.slot_info(prov.ctx, 1, &info);
    info.thumb.rgb565 = nullptr;
    const bool loaded = load && prov.load_slot(prov.ctx, 1, err, sizeof err) == 0;
    genesis_viewer_state_destroy(vs);
    return loaded;
  };
  Rig viewer(0x22, 7);
  version(viewer, 0x22, 0x5B);
  SvStateSlotInfo info{};
  check(!slot(viewer, info, true) && info.damaged && !info.occupied, "a copied file alone is not usable");
  write("carried-from", std::string(64U, '1') + "\n");
  check(slot(viewer, info, true) && info.occupied && viewer.mem.counter == a.mem.counter, "with the list the slot shows and loads");
  check(read("slot-1.sgstate") == bytes, "the slot file is untouched");
  check(!slot(schema, info, true) && info.damaged && std::string(info.note).find("older version") != std::string::npos, std::string("a slot that does not fit says why: ") + info.note);
  std::error_code ec;
  fs::remove_all(dir, ec);
}

void limits_and_negative_attach() {
  {
    Rig bad(0x11, 0, true, true);   // state.mod granted but schema 0
    check(!bad.attached && bad.rejection == "E_STATE_SCHEMA", "state.mod without a schema is refused at attach (E_STATE_SCHEMA): " + bad.rejection);
  }
  {
    auto rt = std::make_unique<GenesisRuntime>();
    auto sched = std::make_unique<GenesisModScheduler>();
    setup(*rt);
    SegaModProvider p = make_provider(false);   // no save/load entries
    ModMem mem;
    GenesisModConfig c{};
    c.mod_id = "x";
    c.provider = &p;
    c.provider_state = &mem;
    c.phase_mask = bit(SEGA_MOD_PHASE_FRAME_BEGIN);
    c.required[0] = cap(SEGA_MOD_CAP_STATE_MOD);
    c.state_schema = 1U;
    const char *why = "";
    check(genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) != 0 && std::string(why) == "E_PROVIDER_ENTRY", "state.mod without save_state/load_state is refused (E_PROVIDER_ENTRY)");
  }
  {   // an oversize provider blob is refused at capture, never truncated
    Rig a(0x11, 7);
    a.provider.save_state = [](void *, uint8_t *, uint32_t, uint32_t *len) { *len = 70000U; return 0; };
    run_to_frame(*a.rt, 2);
    GenesisSnapshotBuffer b{nullptr, 0};
    check(genesis_snapshot_capture(&a.machine, &a.id, nullptr, &b) == GENESIS_SNAPSHOT_MOD_UNAVAILABLE, "a blob over 64 KiB is refused (E_STATE_UNAVAILABLE), not truncated");
  }
}

}  // namespace

// ADR 0422: the processor speed a mod asks for is part of the state, and ends with the mod.
void processor_request() {
  auto rig = [](uint32_t percent) { auto r = std::make_unique<Rig>(0x31, 1, true, true, false, 0, true); r->mem.processor = percent; return r; };
  auto work = [](Rig &r) { const uint32_t from = r.rt->d[2]; run_to_frame(*r.rt, r.rt->virtual_frame_count + 4U); return r.rt->d[2] - from; };
  auto plain = rig(0), same = rig(100), fast = rig(140), least = rig(118), most = rig(233);
  for (Rig *r : {plain.get(), same.get(), fast.get(), least.get(), most.get()}) run_to_frame(*r->rt, 2);
  check(plain->rt->mod_cycle_ticks == 0U && same->rt->mod_cycle_ticks == 0U && same->mem.asked == SEGA_MOD_OK, "nobody asked, and 100 percent, are the console's own");
  check(fast->rt->mod_cycle_ticks == 5U && least->rt->mod_cycle_ticks == 5U && most->rt->mod_cycle_ticks == 3U, "whole ticks, never slower than asked");
  const uint32_t base = work(*plain), faster = work(*fast);
  check(faster > base * 139U / 100U && faster < base * 141U / 100U, "140 percent of the instructions fit in the same frames");
  fast->rt->m68k_cycle_ticks = 6U;
  check(work(*fast) > base * 139U / 100U, "the host's slower choice does not hold the mod's back");
  fast->rt->m68k_cycle_ticks = 3U;
  check(work(*fast) > base * 230U / 100U, "and its faster one counts");
  fast->rt->m68k_cycle_ticks = 0U;

  Shot at, straight, again;
  check(at.take(*fast), "a state with a request captures");
  run_to_frame(*fast->rt, fast->rt->virtual_frame_count + 5U);
  check(straight.take(*fast), "and five frames later");
  fast->mem.processor = 100U;   // the request changes, then the older moment comes back
  run_to_frame(*fast->rt, fast->rt->virtual_frame_count + 1U);
  check(fast->rt->mod_cycle_ticks == 0U, "a later request replaces it");
  fast->mem.processor = 140U;
  check(genesis_snapshot_restore(&fast->machine, &fast->id, at.buf.data, at.buf.size) == GENESIS_SNAPSHOT_OK && fast->rt->mod_cycle_ticks == 5U, "a restore brings the request back before the next callback");
  run_to_frame(*fast->rt, fast->rt->virtual_frame_count + 5U);
  check(again.take(*fast) && again.digest() == straight.digest(), "and the same frames follow");
  auto fresh = rig(140);
  check(genesis_snapshot_restore(&fresh->machine, &fresh->id, at.buf.data, at.buf.size) == GENESIS_SNAPSHOT_OK && fresh->rt->mod_cycle_ticks == 5U, "also in a fresh machine");

  for (const uint32_t wrong : {99U, 234U, 0xFFFFFFFFU}) {
    auto bad = rig(140);
    run_to_frame(*bad->rt, 2);
    bad->mem.processor = wrong;
    run_to_frame(*bad->rt, 4);
    check(bad->mem.asked == SEGA_MOD_E_RANGE && bad->sched->disabled != 0U && bad->rt->mod_cycle_ticks == 0U, "a wrong number is a fault, and a fault ends the request");
    Shot faulted;
    check(faulted.take(*bad) && genesis_snapshot_restore(&bad->machine, &bad->id, faulted.buf.data, faulted.buf.size) == GENESIS_SNAPSHOT_OK, "a faulted mod's state still goes round");
  }
  Rig without(0x32, 1);
  without.mem.processor = 140U;
  run_to_frame(*without.rt, 2);
  check(without.mem.asked == SEGA_MOD_E_CAPABILITY && without.rt->mod_cycle_ticks == 0U, "without render.players there is no request");
  check(genesis_mod_processor(140U) == SEGA_MOD_E_PHASE, "nor outside of a callback");
  genesis_mod_scheduler_detach(most->sched.get());
  check(most->rt->mod_cycle_ticks == 0U, "detaching ends it");
}

int main() {
  round_trip();
  processor_request();
  identity_and_schema();
  unavailable_and_disabled();
  malformed_and_rejected();
  hook_frames_round_trip();
  hook_table_bounds_and_identity();
  rewind_through_a_mod_state_change();
  rom_read_survives_restore_and_rewind();
  carried_states();
  limits_and_negative_attach();
  if (failures != 0) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("genesis_mod_state_tests: ok\n");
  return 0;
}
