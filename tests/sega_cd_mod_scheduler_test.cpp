// SEG-148-T005/T007 (ADR 0329): the Sega CD mod scheduler's refusal, ownership, phase, budget and interception rules and the MODSTATE section, on a synthetic machine (tests/sega_cd_mod_rig.hpp). Every
// expected value is derived by hand from the contract (mod-platform-adapters.md section 3.3, mod-execution-phases.md). No BIOS, disc or commercial byte.
#include "sega_cd_mod_rig.hpp"

#include <cstdio>
#include <cstring>
#include <functional>
#include <map>

namespace {

int failures = 0;
void check(bool ok, const std::string &label) {
  if (!ok) {
    std::printf("FAIL: %s\n", label.c_str());
    ++failures;
  }
}
constexpr uint64_t cap(unsigned id) { return UINT64_C(1) << id; }
constexpr uint32_t bit(uint32_t phase) { return 1U << phase; }
constexpr uint32_t kAll = bit(SEGA_MOD_PHASE_RESET) | bit(SEGA_MOD_PHASE_FRAME_BEGIN) | bit(SEGA_MOD_PHASE_INPUT) | bit(SEGA_MOD_PHASE_POST_INPUT) | bit(SEGA_MOD_PHASE_FRAME_END) | bit(SEGA_MOD_PHASE_RENDER);
constexpr uint64_t kCaps = cap(SEGA_MOD_CAP_MEMORY_READ) | cap(SEGA_MOD_CAP_MEMORY_WRITE) | cap(SEGA_MOD_CAP_INPUT_READ) | cap(SEGA_MOD_CAP_INPUT_INTERCEPT) | cap(SEGA_MOD_CAP_STATE_MOD) |
                           cap(SEGA_MOD_CAP_FRAME_WORK_RAM);
constexpr uint32_t kAllSpaces = (1U << SEGA_SCD_SPACE_MAIN_WORK_RAM) | (1U << SEGA_SCD_SPACE_MAIN_WORD_RAM) | (1U << SEGA_SCD_SPACE_SUB_PRG_RAM) | (1U << SEGA_SCD_SPACE_GATE_COMM);
const ScdModRange kRanges[] = {
    {SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x100U, 0x7F00U, SCD_MOD_ACCESS_READ | SCD_MOD_ACCESS_WRITE},
    {SEGA_SCD_SPACE_MAIN_WORD_RAM, 0U, SCD_WORD_RAM_BYTES, SCD_MOD_ACCESS_READ},
    {SEGA_SCD_SPACE_SUB_PRG_RAM, 0U, SCD_PRG_RAM_BYTES, SCD_MOD_ACCESS_READ},
    {SEGA_SCD_SPACE_GATE_COMM, 0U, SEGA_SCD_GATE_COMM_BYTES, SCD_MOD_ACCESS_READ},
};

// One scripted callback: `script` runs at frame-begin of frame 1 (or the phase asked), everything else is silent.
struct Mod {
  uint32_t at_phase = SEGA_MOD_PHASE_FRAME_BEGIN;
  uint64_t at_frame = 1;
  std::function<void(const SegaModHost *)> script;
  std::function<void(const SegaModHost *)> every;
  uint32_t counter = 0;
  unsigned refuse_loads = 0;   // refuse this many of the next loads
};
void phase_entry(void *state, const SegaModHost *h) {
  auto *m = static_cast<Mod *>(state);
  if (h->phase == SEGA_MOD_PHASE_FRAME_BEGIN) ++m->counter;
  if (m->every) m->every(h);
  if (m->script && h->phase == m->at_phase && h->frame == m->at_frame) m->script(h);
}
int mod_save(void *state, uint8_t *out, uint32_t cap_bytes, uint32_t *len) {
  const auto *m = static_cast<const Mod *>(state);
  if (cap_bytes < 4U) return 1;
  for (unsigned i = 0; i < 4U; ++i) out[i] = static_cast<uint8_t>(m->counter >> (8U * i));
  *len = 4U;
  return 0;
}
int mod_load(void *state, const uint8_t *in, uint32_t len) {
  auto *m = static_cast<Mod *>(state);
  if (m->refuse_loads != 0) {
    --m->refuse_loads;
    return 1;
  }
  if (len != 4U) return 1;
  m->counter = static_cast<uint32_t>(in[0] | (in[1] << 8)) | (static_cast<uint32_t>(in[2] | (in[3] << 8)) << 16);
  return 0;
}

struct Rig {
  scd_rig::Machine machine;
  std::unique_ptr<ScdModScheduler> sched = std::make_unique<ScdModScheduler>();
  Mod mod;
  SegaModProvider provider{};
  ScdModConfig config{};
  std::string rejection;
  ScdMachine &m() { return *machine.m; }
  bool prepare() {
    if (!machine.init()) return false;
    provider.size = sizeof provider;
    provider.abi_major = SEGA_MOD_ABI_MAJOR;
    provider.platform = SEGA_MOD_PLATFORM_SEGA_CD;
    provider.name = "unit";
    provider.implementation_version = 1;
    provider.phase = phase_entry;
    provider.save_state = mod_save;
    provider.load_state = mod_load;
    config.mod_id = "unit";
    config.identity_sha256[0] = 0x5A;
    config.provider = &provider;
    config.provider_state = &mod;
    config.phase_mask = kAll;
    config.required[0] = kCaps;
    config.memory_spaces_read = kAllSpaces;
    config.memory_spaces_write = 1U << SEGA_SCD_SPACE_MAIN_WORK_RAM;
    config.ranges = kRanges;
    config.range_count = 4U;
    config.state_schema = 1U;
    return true;
  }
  bool attach() {
    const char *why = "";
    const bool ok = scd_mod_scheduler_attach(sched.get(), machine.m.get(), &config, &why) == 0;
    rejection = why;
    return ok;
  }
  std::string fault() const { return sched->fault.faulted != 0U ? sched->fault.cause : ""; }
  ~Rig() { scd_mod_scheduler_detach(sched.get()); }
};

// Runs `script` once and returns the fault cause ("" = none).
std::string fault_of(uint32_t phase, const std::function<void(const SegaModHost *)> &script, const std::function<void(ScdMachine &)> &setup = nullptr, const std::function<void(Rig &)> &configure = nullptr) {
  Rig r;
  if (!r.prepare()) return "init";
  if (configure) configure(r);
  r.mod.at_phase = phase;
  r.mod.script = script;
  if (!r.attach()) return "attach:" + r.rejection;
  if (setup) setup(r.m());
  if (!r.machine.run_to_barrier(3U)) return "run";
  return r.fault();
}

uint32_t read_value(const SegaModHost *h, uint32_t space, uint32_t offset, uint32_t width) {
  uint32_t v = 0xDEADBEEFU;
  (void)h->read(space, offset, width, &v);
  return v;
}

void ownership() {
  const auto word = [](uint32_t offset, uint32_t width) { return [=](const SegaModHost *h) { (void)read_value(h, SEGA_SCD_SPACE_MAIN_WORD_RAM, offset, width); }; };
  const auto prg = [](uint32_t offset) { return [=](const SegaModHost *h) { (void)read_value(h, SEGA_SCD_SPACE_SUB_PRG_RAM, offset, 2U); }; };
  // 2M mode: the power-on owner is main (RET = 1); with RET = 0 the sub owns it.
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, word(0x3FFFE, 2)) == "", "2M word RAM owned by main is readable to its last word");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, word(0, 2), [](ScdMachine &m) { m.ga.mode = static_cast<uint8_t>(m.ga.mode & ~SCD_MODE_RET); }) == "owner", "2M word RAM owned by the sub is a deterministic owner fault");
  // 1M mode: main sees one 128 KiB bank (the word interleave of the 2M array); a larger offset is not owned.
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, word(0x20000, 2), [](ScdMachine &m) { m.ga.mode = SCD_MODE_1M; }) == "owner", "1M mode: beyond the main bank is not owned");
  for (const uint8_t ret : {uint8_t{0}, uint8_t{SCD_MODE_RET}}) {
    uint32_t seen = 0;
    check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, [&](const SegaModHost *h) { seen = read_value(h, SEGA_SCD_SPACE_MAIN_WORD_RAM, 4, 4); }, [&](ScdMachine &m) {
            m.ga.mode = static_cast<uint8_t>(SCD_MODE_1M | ret);
            // bank b, bank offset o -> 2M offset 4 * (o / 2) + 2 * b + (o & 1): o = 4..7 -> 8, 9, 12, 13 (+ 2 for bank 1)
            const unsigned base = ret != 0 ? 2U : 0U;
            m.word_ram[8 + base] = 0x11; m.word_ram[9 + base] = 0x22; m.word_ram[12 + base] = 0x33; m.word_ram[13 + base] = 0x44;
          }) == "" && seen == 0x11223344U, "1M mode reads the bank main sees (RET " + std::to_string(ret) + ")");
  }
  // sub PRG RAM: only through main's window: closed (the sub is not held by SBRQ) or another bank is not owned.
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, prg(0), [](ScdMachine &m) { m.ga.prg_window = 0; }) == "owner", "a closed PRG-RAM window is an owner fault");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, prg(0x40000), [](ScdMachine &m) { m.ga.prg_window = 1; m.ga.prg_bank = 1; }) == "owner", "another PRG-RAM bank than the window shows is an owner fault");
  uint32_t seen = 0;
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, [&](const SegaModHost *h) { seen = read_value(h, SEGA_SCD_SPACE_SUB_PRG_RAM, 0x40002, 2); },
                 [](ScdMachine &m) { m.ga.prg_window = 1; m.ga.prg_bank = 2; m.prg_ram[0x40002] = 0xCA; m.prg_ram[0x40003] = 0xFE; }) == "" && seen == 0xCAFEU, "the window's bank is readable big-endian");
  // communication registers: read only, always readable, big-endian words at their documented offsets.
  uint32_t flags = 0, command = 0, status = 0;
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, [&](const SegaModHost *h) {
          flags = read_value(h, SEGA_SCD_SPACE_GATE_COMM, 0, 2);
          command = read_value(h, SEGA_SCD_SPACE_GATE_COMM, 2 + 2 * 7, 2);
          status = read_value(h, SEGA_SCD_SPACE_GATE_COMM, 18, 2);
        }, [](ScdMachine &m) { m.ga.main_flag = 0x12; m.ga.sub_flag = 0x34; m.ga.comcmd[7] = 0xBEEF; m.ga.comstat[0] = 0x5678; }) == "" && flags == 0x1234U && command == 0xBEEFU && status == 0x5678U,
        "gate.comm layout");
}

void rules() {
  const auto write = [](uint32_t space, uint32_t offset, uint32_t width, uint32_t value) { return [=](const SegaModHost *h) { (void)h->write(space, offset, width, value); }; };
  const auto read = [](uint32_t space, uint32_t offset, uint32_t width) { return [=](const SegaModHost *h) { (void)read_value(h, space, offset, width); }; };
  const uint32_t work = SEGA_SCD_SPACE_MAIN_WORK_RAM;
  for (const uint32_t space : {static_cast<uint32_t>(SEGA_SCD_SPACE_MAIN_WORD_RAM), static_cast<uint32_t>(SEGA_SCD_SPACE_SUB_PRG_RAM), static_cast<uint32_t>(SEGA_SCD_SPACE_GATE_COMM)})
    check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, write(space, 0, 2, 1)) == "readonly", "space " + std::to_string(space) + " is read-only");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, read(9, 0, 1)) == "space" && fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, write(0, 0x100, 1, 1)) == "space", "an undeclared space is a space fault");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, read(work, 0xFF, 1)) == "range" && fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, write(work, 0x7FFF, 2, 1)) != "" , "outside the declared range");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, read(work, 0x101, 2)) == "alignment" && fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, write(work, 0x101, 4, 1)) == "alignment" &&
        fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, read(work, 0x101, 1)) == "", "16/32-bit accesses are even-aligned");
  check(fault_of(SEGA_MOD_PHASE_INPUT, write(work, 0x100, 1, 1)) == "phase" && fault_of(SEGA_MOD_PHASE_RESET, write(work, 0x100, 1, 1), nullptr, [](Rig &r) { r.mod.at_frame = 0; }) == "phase" &&
        fault_of(SEGA_MOD_PHASE_RENDER, write(work, 0x100, 1, 1)) == "phase", "writes only in frame-begin, post-input and frame-end");
  check(fault_of(SEGA_MOD_PHASE_RENDER, read(SEGA_SCD_SPACE_MAIN_WORD_RAM, 0, 2)) == "space" && fault_of(SEGA_MOD_PHASE_RENDER, read(work, 0x100, 2)) == "", "render reads the work-RAM copy only");
  check(fault_of(SEGA_MOD_PHASE_POST_INPUT, [](const SegaModHost *h) { (void)h->input_set(1, 0); }) == "phase", "input is replaced only in input");
  // each space needs its own capability, whatever ranges say
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, read(SEGA_SCD_SPACE_MAIN_WORD_RAM, 0, 2), nullptr, [](Rig &r) { r.config.memory_spaces_read = 1U << SEGA_SCD_SPACE_MAIN_WORK_RAM; r.config.range_count = 1U; }) == "capability",
        "reading word RAM without memory.read.main.word_ram is a capability fault");
  check(fault_of(SEGA_MOD_PHASE_FRAME_BEGIN, [](const SegaModHost *h) { for (unsigned i = 0; i <= SCD_MOD_WRITE_OPS_MAX; ++i) (void)h->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x100 + 2 * (i % 100), 2, 1); }) == "budget", "the write budget");
}

void staging_and_interception() {
  Rig r;
  check(r.prepare(), "init");
  uint32_t inside = 0, at_post = 0xFFFF;
  r.mod.at_frame = 1;
  r.mod.script = [&](const SegaModHost *h) {
    (void)h->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x200, 4, 0x01020304U);
    (void)h->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x201 + 1, 1, 0xAAU);
    inside = read_value(h, SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x202, 2);   // reads its own staged writes: AA 04
  };
  r.mod.every = [&](const SegaModHost *h) {
    if (h->phase == SEGA_MOD_PHASE_INPUT && h->frame == 2U) (void)h->input_set(1U, SEGA_SCD_BUTTON_RIGHT);
    if (h->phase == SEGA_MOD_PHASE_POST_INPUT && h->frame == 2U) (void)h->input_get(1U, &at_post);
  };
  check(r.attach(), "attach: " + r.rejection);
  check(r.machine.run_to_barrier(2U), "run");
  check(inside == 0xAA04U && r.m().work_ram[0x200] == 0x01 && r.m().work_ram[0x202] == 0xAA && r.m().work_ram[0x203] == 0x04, "staged writes are visible inside the callback and committed big-endian in order");
  check(r.m().pad_intercept != nullptr && r.m().pad_intercept[0] == SEGA_SCD_BUTTON_RIGHT && at_post == SEGA_SCD_BUTTON_RIGHT, "a changed input is what the guest reads in that frame");
  check(r.machine.run_to_barrier(3U) && r.m().pad_intercept == nullptr, "an interception holds for exactly one frame");
  // a faulted callback commits nothing, releases the pad and disables the mod; the guest goes on
  Rig f;
  check(f.prepare(), "init");
  f.mod.at_phase = SEGA_MOD_PHASE_INPUT;
  f.mod.at_frame = 2;
  f.mod.script = [](const SegaModHost *h) { (void)h->input_set(1U, 1U); (void)h->input_set(3U, 1U); };
  check(f.attach(), "attach");
  check(f.machine.run_to_barrier(6U), "the guest runs on");
  check(f.fault() == "range" && f.sched->disabled == 1U && f.m().pad_intercept == nullptr && f.mod.counter == 3U, "nothing of the faulted callback is committed and no later callback runs (frame-begin 0..2 only)");
}

void state() {
  const auto capture = [](ScdMachine &m, ScdSnapshotBuffer &b) { return scd_snapshot_capture(&m, nullptr, &b); };
  Rig a;
  check(a.prepare() && a.attach(), "attach");
  check(a.machine.run_to_barrier(4U), "run");
  ScdSnapshotBuffer saved{nullptr, 0};
  check(capture(a.m(), saved) == SCD_SNAPSHOT_OK, "capture at the barrier");
  const uint32_t counter = a.mod.counter;
  check(counter == 5U, "at the barrier after 4 frames the frame-begin of frames 0..4 has run, got " + std::to_string(counter));
  check(a.machine.run_to_barrier(9U) && a.mod.counter == 10U, "run on");
  a.mod.refuse_loads = 1;
  const uint64_t onsets = a.m().vdp_frames;
  check(scd_snapshot_validate(&a.m(), saved.data, saved.size, nullptr) == SCD_SNAPSHOT_OK, "validation never calls the mod's load");
  check(scd_snapshot_restore(&a.m(), saved.data, saved.size) == SCD_SNAPSHOT_MOD_REJECTED && a.m().vdp_frames == onsets && a.mod.counter == 10U && a.sched->disabled == 0U,
        "a mod that refuses its data leaves the machine and the mod unchanged");
  check(scd_snapshot_restore(&a.m(), saved.data, saved.size) == SCD_SNAPSHOT_OK && a.mod.counter == counter && a.m().vdp_frames == 4U, "restore");
  ScdSnapshotBuffer again{nullptr, 0};
  check(capture(a.m(), again) == SCD_SNAPSHOT_OK && again.size == saved.size && std::memcmp(again.data, saved.data, saved.size) == 0, "restore then capture is the identical state, mod data included");
  scd_snapshot_buffer_free(&again);

  // a mod that cannot even take its previous data back is disabled with cause `state`; the guest is still unchanged
  Rig stuck;
  check(stuck.prepare() && stuck.attach() && stuck.machine.run_to_barrier(6U), "run");
  stuck.mod.refuse_loads = 2;
  check(scd_snapshot_restore(&stuck.m(), saved.data, saved.size) == SCD_SNAPSHOT_MOD_REJECTED && stuck.m().vdp_frames == 6U && stuck.fault() == "state" && stuck.sched->disabled == 1U, "a twice refusing mod is disabled, guest unchanged");

  // another mod identity, configuration or schema is refused and nothing changes
  const std::function<void(Rig &)> others[] = {[](Rig &r) { r.config.identity_sha256[0] = 0x5B; }, [](Rig &r) { r.config.state_schema = 2U; }, [](Rig &r) { r.config.range_count = 3U; },
                                               [](Rig &r) { r.provider.implementation_version = 2U; }};
  for (const auto &change : others) {
    Rig b;
    check(b.prepare(), "init");
    change(b);
    check(b.attach() && b.machine.run_to_barrier(2U), "other mod runs");
    check(scd_snapshot_restore(&b.m(), saved.data, saved.size) == SCD_SNAPSHOT_MOD_MISMATCH && b.m().vdp_frames == 2U && b.mod.counter == 3U, "another mod or configuration is E_STATE_MOD_MISMATCH");
  }
  // a mod on one side only
  scd_rig::Machine vanilla;
  check(vanilla.init() && vanilla.run_to_barrier(2U), "a machine without a mod");
  check(scd_snapshot_restore(vanilla.m.get(), saved.data, saved.size) == SCD_SNAPSHOT_MOD_MISMATCH && vanilla.m->vdp_frames == 2U, "a modded state is refused by an unmodded machine");
  ScdSnapshotBuffer plain{nullptr, 0};
  check(capture(*vanilla.m, plain) == SCD_SNAPSHOT_OK, "vanilla capture");
  check(scd_snapshot_restore(&a.m(), plain.data, plain.size) == SCD_SNAPSHOT_MOD_MISMATCH, "an unmodded state is refused by a modded machine");
  // a different disc identity
  Rig other_disc;
  check(other_disc.prepare(), "init");
  other_disc.machine.disc_identity = std::string(64U, 'c');
  other_disc.machine.program.disc.identity = other_disc.machine.disc_identity.c_str();
  check(other_disc.attach() && other_disc.machine.run_to_barrier(1U) && scd_snapshot_restore(&other_disc.m(), saved.data, saved.size) == SCD_SNAPSHOT_WRONG_DISC, "another (patched) disc identity is refused");
  // ADR 0414: a newer version of the mod takes over the state of the version it was updated from, also on another build of the patched disc
  {
    uint8_t from[2][32] = {{0x99}, {}};
    std::memcpy(from[1], a.config.identity_sha256, 32U);
    ScdSnapshotBuffer copy{nullptr, 0};
    Rig newer;
    check(newer.prepare(), "init");
    newer.config.identity_sha256[0] ^= 0xFFU;
    newer.provider.implementation_version = 2U;
    newer.machine.disc_identity = std::string(64U, 'd');
    newer.machine.program.disc.identity = newer.machine.disc_identity.c_str();
    check(newer.attach() && newer.machine.run_to_barrier(2U), "the newer version runs");
    check(scd_snapshot_adopt(&newer.m(), from, 1U, saved.data, saved.size, &copy) == SCD_SNAPSHOT_OK && copy.data == nullptr, "a version that is not in the list is not adopted");
    check(scd_snapshot_adopt(&newer.m(), from, 2U, saved.data, saved.size, &copy) == SCD_SNAPSHOT_OK && copy.data != nullptr && scd_snapshot_restore(&newer.m(), copy.data, copy.size) == SCD_SNAPSHOT_OK &&
              newer.mod.counter == counter && newer.m().vdp_frames == 4U, "a listed version is adopted and restores");
    ScdSnapshotBuffer own{nullptr, 0};
    check(capture(newer.m(), own) == SCD_SNAPSHOT_OK && own.size == copy.size && std::memcmp(own.data, copy.data, copy.size) == 0, "the newer version's own state of that moment is the same bytes");
    scd_snapshot_buffer_free(&own);
    check(scd_snapshot_adopt(&newer.m(), from, 2U, copy.data, copy.size, &own) == SCD_SNAPSHOT_OK && own.data == nullptr, "a state of this version is used as it is");
    scd_snapshot_buffer_free(&copy);
    Rig schema;
    check(schema.prepare(), "init");
    schema.config.identity_sha256[0] ^= 0xFFU;
    schema.config.state_schema = 2U;
    check(schema.attach() && schema.machine.run_to_barrier(2U) && scd_snapshot_adopt(&schema.m(), from, 2U, saved.data, saved.size, &copy) == SCD_SNAPSHOT_OLDER_VERSION && copy.data == nullptr,
          "another declared state schema is refused");
  }
  // damage: every single-byte flip in the MODSTATE bytes is refused by the container digest
  std::vector<uint8_t> damaged(saved.data, saved.data + saved.size);
  damaged[damaged.size() - 40U] ^= 1U;
  check(scd_snapshot_restore(&a.m(), damaged.data(), damaged.size()) == SCD_SNAPSHOT_INTEGRITY, "a damaged state");
  scd_snapshot_buffer_free(&saved);
  scd_snapshot_buffer_free(&plain);

  // a guest-affecting mod without state.mod can never be saved
  Rig unsaved;
  check(unsaved.prepare(), "init");
  unsaved.config.required[0] = kCaps & ~cap(SEGA_MOD_CAP_STATE_MOD);
  unsaved.config.state_schema = 0U;
  check(unsaved.attach() && unsaved.machine.run_to_barrier(2U), "run");
  ScdSnapshotBuffer none{nullptr, 0};
  const char *why = scd_snapshot_refusal(&unsaved.m());
  check(capture(unsaved.m(), none) == SCD_SNAPSHOT_NOT_CAPTURABLE && why != nullptr && std::string(why).find("state.mod") != std::string::npos, "a mod without state.mod declares its session unsaveable");

  // rewind exactness: capture, run on, restore, run the same distance again: identical canonical states
  Rig w;
  check(w.prepare(), "init");
  w.mod.every = [&](const SegaModHost *h) { if (h->phase == SEGA_MOD_PHASE_FRAME_END) (void)h->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x300, 4, w.mod.counter * 3U); };
  check(w.attach() && w.machine.run_to_barrier(3U), "run");
  ScdSnapshotBuffer moment{nullptr, 0}, first{nullptr, 0}, second{nullptr, 0};
  uint8_t log_first[32], log_second[32];
  check(capture(w.m(), moment) == SCD_SNAPSHOT_OK && w.machine.run_to_barrier(8U) && capture(w.m(), first) == SCD_SNAPSHOT_OK, "forward");
  scd_mod_write_log_digest(w.sched.get(), log_first);
  check(scd_snapshot_restore(&w.m(), moment.data, moment.size) == SCD_SNAPSHOT_OK && w.machine.run_to_barrier(8U) && capture(w.m(), second) == SCD_SNAPSHOT_OK, "rewind and replay");
  scd_mod_write_log_digest(w.sched.get(), log_second);
  check(first.size == second.size && std::memcmp(first.data, second.data, first.size) == 0 && std::memcmp(log_first, log_second, 32) == 0, "the replayed future is identical, write witness included");
  scd_snapshot_buffer_free(&moment);
  scd_snapshot_buffer_free(&first);
  scd_snapshot_buffer_free(&second);
}

// ---- a restore that ends in a `state` fault WHILE an interception is active (phases section 6.2: a refused restore never leaves a changed guest) ----
// Every section of two containers except MODSTATE (id 19), byte for byte. Layout: scd_snapshot.c (156-byte header, section count at 28, 12-byte entries id/flags/offset/length).
std::string guest_difference(const ScdSnapshotBuffer &a, const ScdSnapshotBuffer &b) {
  const auto sections = [](const ScdSnapshotBuffer &s) {
    std::map<uint32_t, std::string> out;
    if (s.data == nullptr) return out;
    const auto le = [&](uint32_t at, uint32_t bytes) {   // little-endian, unsigned throughout
      uint32_t value = 0;
      for (uint32_t k = 0; k < bytes; ++k) value |= static_cast<uint32_t>(s.data[at + k]) << (8U * k);
      return value;
    };
    const auto u32 = [&](uint32_t at) { return le(at, 4U); };
    for (uint32_t i = 0, n = u32(28); i < n; ++i) {
      const uint32_t at = 156U + 12U * i, id = le(at, 2U);
      if (id != 19U) out[id] = std::string(reinterpret_cast<const char *>(s.data) + u32(at + 4), u32(at + 8));
    }
    return out;
  };
  const auto x = sections(a), y = sections(b);
  if (x.size() != 17U || y.size() != x.size()) return "section sets";
  std::string differ;
  for (const auto &[id, bytes] : x)
    if (y.count(id) == 0U || y.at(id) != bytes) differ += " " + std::to_string(id);
  return differ;
}
uint16_t guest_pad1(ScdMachine &m) {
  void *host = nullptr, *raster = nullptr, *line0 = nullptr;
  size_t a = 0, b = 0, c = 0;
  ScdVdpHostFields fields;
  return scd_vdp_host_access(&m, &host, &a, &raster, &b, &line0, &c, &fields) == 0 ? static_cast<const GenesisRuntime *>(host)->pad1 : 0xEEU;
}

void refused_restore_during_interception() {
  // The player holds B from frame 1; the mod shows the guest Right instead, in frame 2 only. The mod writes nothing, so a run that never attempts a restore is the reference for the guest.
  const auto start = [](Rig &r) {
    if (!r.prepare() || scd_input_live_begin(&r.m(), 0, 0) != 0) return false;
    r.mod.every = [](const SegaModHost *h) {
      if (h->phase == SEGA_MOD_PHASE_INPUT && h->frame == 2U) (void)h->input_set(1U, SEGA_SCD_BUTTON_RIGHT);
    };
    return r.attach() && r.machine.run_to_barrier(0U) && scd_input_live_sample(&r.m(), r.m().vdp_onset, SEGA_SCD_BUTTON_B) == SCD_LIVE_SAMPLE_OK && r.machine.run_to_barrier(2U);
  };
  const auto capture = [](ScdMachine &m, ScdSnapshotBuffer &b) { return scd_snapshot_capture(&m, nullptr, &b) == SCD_SNAPSHOT_OK; };
  Rig refused, again, reference;
  check(start(refused) && start(again) && start(reference), "start");
  check(guest_pad1(refused.m()) == SEGA_SCD_BUTTON_RIGHT && refused.m().input->pad[0] == SEGA_SCD_BUTTON_B && refused.m().pad_intercept != nullptr, "at the barrier an interception is active: the guest sees Right, the player holds B");
  ScdSnapshotBuffer before{nullptr, 0}, before_again{nullptr, 0}, after{nullptr, 0}, after_again{nullptr, 0}, next{nullptr, 0}, next_reference{nullptr, 0};
  check(capture(refused.m(), before) && capture(again.m(), before_again), "capture");
  for (Rig *r : {&refused, &again}) {
    r->mod.refuse_loads = 2;   // the incoming data and the previous data are both refused
    const ScdSnapshotBuffer &state = r == &refused ? before : before_again;
    check(scd_snapshot_restore(&r->m(), state.data, state.size) == SCD_SNAPSHOT_MOD_REJECTED, "the restore is refused");
  }
  check(refused.fault() == "state" && refused.sched->disabled == 1U && std::string(refused.sched->fault.text) == "E_MOD_FAULT cause=state mod=unit phase=reset frame=2",
        std::string("the fault is classified: ") + refused.sched->fault.text);
  check(guest_pad1(refused.m()) == SEGA_SCD_BUTTON_RIGHT, "the guest-visible pad is unchanged by the refused restore");
  check(capture(refused.m(), after), "the session can still be captured at the same barrier");
  check(guest_difference(before, after).empty(), "no guest section changed:" + guest_difference(before, after));
  check(scd_snapshot_restore(&refused.m(), after.data, after.size) == SCD_SNAPSHOT_OK && guest_pad1(refused.m()) == SEGA_SCD_BUTTON_RIGHT, "that state restores (a disabled mod with its release pending)");
  // safe continuation: the next input boundary hands the guest the physical pad again, and the guest is the one of a run that never tried to restore
  const uint32_t callbacks = refused.mod.counter;
  check(refused.machine.run_to_barrier(3U) && again.machine.run_to_barrier(3U) && reference.machine.run_to_barrier(3U), "run on");
  check(refused.m().pad_intercept == nullptr && guest_pad1(refused.m()) == SEGA_SCD_BUTTON_B && refused.mod.counter == callbacks, "released at the next input boundary; the disabled mod is not called");
  check(capture(refused.m(), next) && capture(reference.m(), next_reference) && guest_difference(next, next_reference).empty(), "the guest equals the reference:" + guest_difference(next, next_reference));
  check(capture(again.m(), after_again) && after_again.size == next.size && guest_difference(after_again, next).empty(), "the continuation is deterministic");
  // the pending-release state is usable in another session of the same mod, and releases there too
  Rig other;
  check(start(other) && scd_snapshot_restore(&other.m(), after.data, after.size) == SCD_SNAPSHOT_OK && other.sched->disabled == 1U && other.machine.run_to_barrier(3U) &&
        other.m().pad_intercept == nullptr && guest_pad1(other.m()) == SEGA_SCD_BUTTON_B, "a restored pending release completes");
  for (ScdSnapshotBuffer *b : {&before, &before_again, &after, &after_again, &next, &next_reference}) scd_snapshot_buffer_free(b);
}

void attach_refusals() {
  const auto refusal = [](const std::function<void(Rig &)> &change) {
    Rig r;
    if (!r.prepare()) return std::string("init");
    change(r);
    return r.attach() ? std::string() : r.rejection;
  };
  check(refusal([](Rig &r) { r.m().bios = nullptr; }) == "E_PROFILE_UNSUPPORTED", "the synthetic profile has no frame boundary for phases");
  check(refusal([](Rig &r) { r.provider.platform = SEGA_MOD_PLATFORM_GENESIS; }) == "E_ABI_PLATFORM", "another platform's provider");
  check(refusal([](Rig &r) { r.config.required[0] |= cap(SEGA_MOD_CAP_HOOK_FUNCTION); }) == "E_CAPABILITY_UNSUPPORTED", "no function hooks");
  check(refusal([](Rig &r) { r.config.required[0] |= cap(SEGA_MOD_CAP_OVERLAY_RGBA); }) == "E_CAPABILITY_UNSUPPORTED", "no overlay yet");
  check(refusal([](Rig &r) { r.config.phase_mask = bit(SEGA_MOD_PHASE_HOOK_ENTRY); }) == "E_PHASE_UNSUPPORTED", "no hook phase");
  static const ScdModRange writable_word[] = {{SEGA_SCD_SPACE_MAIN_WORD_RAM, 0U, 16U, SCD_MOD_ACCESS_WRITE}};
  check(refusal([](Rig &r) { r.config.ranges = writable_word; r.config.range_count = 1U; }) == "E_RANGE_DECLARATION", "a writable word-RAM range");
}

// SEG-145-T013 (ADR 0331): the Sega CD audio resolver (main work RAM only, big-endian, aligned). Hand-derived values; the rows are invented.
constexpr uint64_t kSend = cap(SEGA_MOD_CAP_AUDIO_COMMAND_SEND), kEvent = cap(SEGA_MOD_CAP_AUDIO_EVENT_READ);
const ScdModAudioEntry kAudio[] = {{"sfx", "hit", SCD_MOD_AUDIO_COMMAND, SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x40U, 2U, 0x1234U}, {"seen", "hit", SCD_MOD_AUDIO_EVENT, SEGA_SCD_SPACE_MAIN_WORK_RAM, 0x40U, 2U, 0x1234U}};

void audio_resolver() {
  const auto configure = [](Rig &r, const ScdModAudioEntry *rows, uint32_t count) {
    r.config.required[0] = kSend | kEvent | cap(SEGA_MOD_CAP_STATE_MOD);
    r.config.memory_spaces_read = r.config.memory_spaces_write = 0U;
    r.config.range_count = 0U;   // an audio-only mod declares no memory range
    r.config.audio = rows;
    r.config.audio_count = count;
  };
  {
    Rig r;
    check(r.prepare(), "audio: init");
    configure(r, kAudio, 2U);
    std::string live, render;
    int command = -1;
    r.mod.every = [&](const SegaModHost *h) {
      const SegaModAudioApi *a = static_cast<const SegaCdFeatures *>(h->platform_features)->audio;
      char name[SEGA_MOD_AUDIO_NAME_BYTES];
      if (h->frame != 1U) return;
      if (h->phase == SEGA_MOD_PHASE_FRAME_END) {
        command = a->play_sfx("hit");
        (void)a->read_event("seen", name);
        live = name;
      }
      if (h->phase == SEGA_MOD_PHASE_RENDER) {
        (void)a->read_event("seen", name);
        render = name;
      }
    };
    check(r.attach(), "audio: a declared interface attaches: " + r.rejection);
    check(r.machine.run_to_barrier(3U), "audio: run");
    check(command == SEGA_MOD_OK && r.m().work_ram[0x40] == 0x12 && r.m().work_ram[0x41] == 0x34, "audio: a command is a big-endian write of the declared value");
    check(live == "hit" && render == "hit" && r.fault().empty(), "audio: the event level sees the staged command at frame-end and the copy in render: '" + live + "' '" + render + "' " + r.fault());
  }
  {   // a command staged by a callback that then faults (same callback) is discarded with it
    Rig r, control;
    check(r.prepare() && control.prepare(), "audio: fault rigs init");
    configure(r, kAudio, 2U);
    configure(control, kAudio, 2U);
    int command = -1;
    r.mod.every = [&](const SegaModHost *h) {
      if (h->phase != SEGA_MOD_PHASE_FRAME_END || h->frame != 1U) return;
      const SegaModAudioApi *a = static_cast<const SegaCdFeatures *>(h->platform_features)->audio;
      command = a->play_sfx("hit");
      (void)a->play_sfx("miss");   // not a declared value
    };
    check(r.attach() && control.attach(), "audio: fault rigs attach " + r.rejection + control.rejection);
    check(r.machine.run_to_barrier(3U) && control.machine.run_to_barrier(3U), "audio: fault rigs run");
    check(command == SEGA_MOD_OK && r.fault() == "audio-name", "audio: the first command was staged and the same callback then faulted: " + r.fault());
    check(r.m().work_ram[0x40] == 0U && r.m().work_ram[0x41] == 0U, "audio: a faulted callback leaves the mailbox unchanged");
    uint8_t faulted[32], none[32];
    scd_mod_write_log_digest(r.sched.get(), faulted);
    scd_mod_write_log_digest(control.sched.get(), none);
    check(r.sched->write_total == 0U && std::memcmp(faulted, none, 32U) == 0, "audio: no staged command enters the committed-write witness");
  }
  for (const bool stateful : {false, true}) {   // an audio-command-only mod: no state without state.mod (the stateful twin is the control: the same barrier captures)
    Rig r;
    check(r.prepare(), "audio: state init");
    configure(r, kAudio, 1U);
    r.config.required[0] = kSend | (stateful ? cap(SEGA_MOD_CAP_STATE_MOD) : 0U);
    r.config.state_schema = stateful ? 1U : 0U;
    check(r.attach(), "audio: command-only attach " + r.rejection);
    check(r.machine.run_to_barrier(2U), "audio: command-only run");
    ScdSnapshotBuffer b{nullptr, 0};
    const bool captured = scd_snapshot_capture(&r.m(), nullptr, &b) == SCD_SNAPSHOT_OK;
    const bool unavailable = r.sched->state_codec.unavailable(r.sched->state_codec.context) != nullptr;
    check(captured == stateful && unavailable != stateful,
          stateful ? "audio: with state.mod the command-only mod captures a state" : "audio: a command-sending mod without state.mod never produces a state");
    scd_snapshot_buffer_free(&b);
  }
  const auto refusal = [&](const std::function<void(ScdModAudioEntry *)> &mutate, uint32_t count = 2U) {
    ScdModAudioEntry rows[2] = {kAudio[0], kAudio[1]};
    mutate(rows);
    Rig r;
    if (!r.prepare()) return std::string("init");
    configure(r, rows, count);
    return r.attach() ? std::string("accepted") : r.rejection;
  };
  for (const uint32_t space : {static_cast<uint32_t>(SEGA_SCD_SPACE_MAIN_WORD_RAM), static_cast<uint32_t>(SEGA_SCD_SPACE_SUB_PRG_RAM), static_cast<uint32_t>(SEGA_SCD_SPACE_GATE_COMM), 0U})
    check(refusal([space](ScdModAudioEntry *a) { a[0].space = space; }) == "E_AUDIO_MAPPING", "audio: only main work RAM is served (space-explicit)");
  check(refusal([](ScdModAudioEntry *a) { a[0].offset = 0x41U; }) == "E_AUDIO_MAPPING", "audio: a misaligned word");
  check(refusal([](ScdModAudioEntry *a) { a[0].offset = 0xFFFFU; }) == "E_AUDIO_MAPPING", "audio: outside work RAM");
  check(refusal([](ScdModAudioEntry *a) { a[0].mapping = "voice"; }) == "E_AUDIO_MAPPING", "audio: a command channel is sfx or music");
  check(refusal([](ScdModAudioEntry *) {}, 1U) == "E_AUDIO_TARGET", "audio: a required capability without a mapping of its kind");
  {
    Rig a, b;
    ScdModAudioEntry other[2] = {kAudio[0], kAudio[1]};
    other[0].value = 0x1235U;
    check(a.prepare() && b.prepare(), "audio: init");
    configure(a, kAudio, 2U);
    configure(b, other, 2U);
    check(a.attach(), "audio: first attach " + a.rejection);
    uint8_t first[32];
    std::memcpy(first, a.sched->state_codec.compat, 32U);
    scd_mod_scheduler_detach(a.sched.get());
    check(b.attach() && std::memcmp(first, b.sched->state_codec.compat, 32U) != 0, "audio: the declared interface is part of the state compatibility digest");
  }
}

}  // namespace

int main() {
  audio_resolver();
  ownership();
  rules();
  staging_and_interception();
  state();
  refused_restore_during_interception();
  attach_refusals();
  if (failures != 0) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("sega_cd_mod_scheduler_tests: ok\n");
  return 0;
}
