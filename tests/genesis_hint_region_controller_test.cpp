// SEG-055: runtime-level synthetic fixtures for
//   * the VDP H-interrupt counter and level-4 admission (line schedule, enable gating, SR masking, IRQ6/IRQ4 priority,
//     missing-handler fail-closed behavior, STOP wake-up),
//   * console region profiles (Japan NTSC / USA NTSC / Europe PAL) driving the guest-visible version register, selection
//     from the host API and from SEGARECOMP_GENESIS_REGION, PAL admitted as a 60 Hz approximation (runtime_hz 60 / hardware_hz 50),
//     the single-byte/WORD startup probe shapes and their fail-closed neighbours, and a guest-visible region check taking
//     different compatibility branches under different hardware profiles,
//   * independent Player 1 / Player 2 controller ports.
// Project-authored synthetic state only; no ROM, no host clock. Interrupt-frame returns (RTE) are modelled by restoring
// SR/SP, exactly what the guest's RTE does.
#include "runtime.h"
#include "../libs/device/sega/genesis/include/segarecomp/device/sega/genesis/controller_io_contract.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <memory>
#include <vector>

extern "C" void genesis_m68k_enter_stopped_state(GenesisRuntime *runtime);

namespace {
int failures = 0;
void check(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}

constexpr uint32_t kRamBegin = 0x00FF0000u;
constexpr uint32_t kHint = 0x500u;
constexpr uint32_t kVint = 0x300u;
constexpr uint32_t kMain = 0x200u;

std::unique_ptr<GenesisRuntime> make_runtime() {
  auto r = std::make_unique<GenesisRuntime>();
  std::memset(r.get(), 0, sizeof(*r));
  r->pc = kMain;
  r->sr = 0x2000u;
  r->a[7] = kRamBegin + 0x8000u;
  r->devices.vdp.registers[1] = 0x04;  // Mode 5; IE0 clear unless a test sets it
  return r;
}

void install_hint_handler(GenesisRuntime &r) {
  r.software_exception_handler_entry[GENESIS_M68K_VECTOR_LEVEL4_AUTOVECTOR] = kHint;
  r.software_exception_handler_present[GENESIS_M68K_VECTOR_LEVEL4_AUTOVECTOR] = 1;
}

struct Entry { unsigned line; uint32_t handler; };
struct Trace {
  std::vector<Entry> entries;
  bool stopped = false;
  GenesisControlTransfer stop{};
};

// Retires 4-cycle instructions until `frames` virtual frames have elapsed, recording every accepted interrupt (its handler
// and the scanline it was accepted on) and modelling the handler's RTE.
Trace drive(GenesisRuntime &r, unsigned frames, uint16_t restore_sr = 0x2000u) {
  Trace trace;
  uint32_t pc = r.pc;
  const uint64_t target = r.virtual_frame_count + frames;
  while (r.virtual_frame_count < target) {
    const GenesisControlTransfer t = genesis_runtime_retire_m68k_instruction(&r, 4u, pc);
    if (t.kind == GENESIS_STOP) {
      trace.stopped = true;
      trace.stop = t;
      return trace;
    }
    if (t.next_pc == kHint || t.next_pc == kVint) {
      trace.entries.push_back({(unsigned)((r.scheduler.master_ticks / GENESIS_NTSC_MASTER_TICKS_PER_LINE) % GENESIS_NTSC_LINES_PER_FRAME), t.next_pc});
      r.sr = restore_sr;  // RTE: restores SR (mask) and pops the six-byte frame
      r.a[7] += 6u;
      pc = kMain;
    } else {
      pc = t.next_pc;
    }
  }
  return trace;
}

std::vector<unsigned> lines_of(const Trace &t, uint32_t handler, unsigned from_frame_index, unsigned frame_count,
                               uint64_t frame_start_line) {
  std::vector<unsigned> out;
  (void)from_frame_index;
  (void)frame_count;
  (void)frame_start_line;
  for (const Entry &e : t.entries)
    if (e.handler == handler) out.push_back(e.line);
  return out;
}

void test_hint_counter_schedule() {
  auto r = make_runtime();
  install_hint_handler(*r);
  r->devices.vdp.registers[0] = 0x10;   // H-interrupt enable
  r->devices.vdp.registers[10] = 9;     // every 10th line
  const Trace t = drive(*r, 3);
  check(!t.stopped, "H-interrupt run does not stop");
  const std::vector<unsigned> lines = lines_of(t, kHint, 0, 3, 0);
  check(lines.size() == 66u, "reg #10 = 9: 22 H-interrupts per 224-line active display over 3 frames (66)");
  bool all = lines.size() == 66u;
  for (std::size_t i = 0; all && i < lines.size(); ++i) {
    const unsigned within_frame = (unsigned)(i % 22u);
    all = lines[i] == 9u + 10u * within_frame;
  }
  check(all, "H-interrupts occur on lines 9, 19, 29, ... 219 of every frame (N + 1 line period, counter reloaded each frame)");

  auto every = make_runtime();
  install_hint_handler(*every);
  every->devices.vdp.registers[0] = 0x10;
  every->devices.vdp.registers[10] = 0;
  const Trace e = drive(*every, 2);
  // One on each of the 224 active lines, plus the documented extra latch when the counter is still zero as line 224 begins.
  check(!e.stopped && lines_of(e, kHint, 0, 2, 0).size() == 450u, "reg #10 = 0: one H-interrupt on each active line plus the line-224 latch (225 per frame)");

  auto big = make_runtime();
  install_hint_handler(*big);
  big->devices.vdp.registers[0] = 0x10;
  big->devices.vdp.registers[10] = 250;  // longer than the active display: never fires except through the line-224 rule
  const Trace b = drive(*big, 2);
  check(!b.stopped && lines_of(b, kHint, 0, 2, 0).empty(), "a counter longer than the active display raises no H-interrupt");
}

void test_hint_enable_gating_and_latch() {
  auto r = make_runtime();
  install_hint_handler(*r);
  r->devices.vdp.registers[0] = 0x00;  // disabled
  r->devices.vdp.registers[10] = 9;
  const Trace off = drive(*r, 1);
  check(!off.stopped && off.entries.empty(), "H-interrupt disabled (register #0 bit 4 clear): nothing is taken");
  check(r->raster.hint_pending == 1u, "the request is latched while disabled");
  // Enabling later takes the latched request at the next retirement boundary, then clears it.
  r->devices.vdp.registers[0] = 0x10;
  const GenesisControlTransfer t = genesis_runtime_retire_m68k_instruction(r.get(), 4u, kMain);
  check(t.next_pc == kHint && r->raster.hint_pending == 0u, "a latched H-interrupt is taken once it is enabled, and the latch clears");
}

void test_hint_sr_mask_and_priority() {
  auto r = make_runtime();
  install_hint_handler(*r);
  r->devices.vdp.registers[0] = 0x10;
  r->devices.vdp.registers[10] = 9;
  r->sr = 0x2400u;  // mask 4 blocks level 4
  const Trace masked = drive(*r, 1, 0x2400u);
  check(!masked.stopped && masked.entries.empty() && r->raster.hint_pending == 1u, "interrupt mask 4 blocks the level-4 H-interrupt (stays pending)");
  r->sr = 0x2300u;  // mask 3 admits it
  const GenesisControlTransfer t = genesis_runtime_retire_m68k_instruction(r.get(), 4u, kMain);
  check(t.next_pc == kHint && (r->sr & 0x0700u) == 0x0400u && (r->sr & 0x2000u) == 0x2000u,
        "accepted H-interrupt enters supervisor mode and raises the mask to level 4");

  // Line 224: reg #10 = 224 latches the H-interrupt on the same boundary as the VBlank onset; level 6 wins, level 4 follows.
  auto p = make_runtime();
  install_hint_handler(*p);
  p->irq6_handler_entry = kVint;
  p->irq6_handler_present = 1u;
  p->devices.vdp.registers[0] = 0x10;
  p->devices.vdp.registers[1] = 0x24;  // Mode 5 + IE0
  p->devices.vdp.registers[10] = 224;
  const Trace pr = drive(*p, 3);
  check(!pr.stopped && pr.entries.size() >= 4u, "priority run produced interrupts");
  bool ordered = pr.entries.size() >= 4u;
  for (std::size_t i = 0; ordered && i + 1u < pr.entries.size(); i += 2u)
    ordered = pr.entries[i].handler == kVint && pr.entries[i + 1u].handler == kHint && pr.entries[i].line == 224u && pr.entries[i + 1u].line == 224u;
  check(ordered, "coincident VBlank (level 6) and H-interrupt (level 4): level 6 is taken first, level 4 right after its RTE");
}

void test_hint_missing_handler_policy() {
  // Default compatibility policy: an enabled H-interrupt without a resolved handler is counted and dropped (what every earlier
  // build did, now observable); strict mode stops fail-closed with the typed diagnostic.
  auto r = make_runtime();  // no vector-28 handler installed
  r->devices.vdp.registers[0] = 0x10;
  r->devices.vdp.registers[10] = 9;
  const Trace t = drive(*r, 1);
  check(!t.stopped && t.entries.empty() && r->raster.hint_undelivered == 22u,
        "default policy: 22 enabled H-interrupts per frame are counted as undelivered and the run continues");
  auto s = make_runtime();
  check(genesis_runtime_set_hint_strict(s.get(), 1) == 0, "strict policy selected before the guest starts");
  s->devices.vdp.registers[0] = 0x10;
  s->devices.vdp.registers[10] = 9;
  const Trace st = drive(*s, 1);
  check(st.stopped && st.stop.stop.stop_class == GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT &&
            st.stop.stop.diagnostic_category == GENESIS_DIAG_HINT_HANDLER_NOT_INSTALLED,
        "strict policy: an enabled H-interrupt without a build-resolved handler stops fail-closed (never silently dropped)");
  auto late = make_runtime();
  (void)genesis_runtime_retire_m68k_instruction(late.get(), 4u, kMain);
  check(genesis_runtime_set_hint_strict(late.get(), 1) == -1 && late->raster.hint_strict == 0u,
        "the policy cannot change once the guest has started");
  auto q = make_runtime();  // disabled: no handler is needed
  q->devices.vdp.registers[0] = 0x00;
  q->devices.vdp.registers[10] = 9;
  check(!drive(*q, 1).stopped && q->raster.hint_undelivered == 0u, "nothing is counted while the H-interrupt is disabled");
  // STOP cannot be woken by an interrupt that cannot be delivered (default policy): explicit diagnostic, no spinning.
  auto w = make_runtime();
  w->devices.vdp.registers[0] = 0x10;
  w->devices.vdp.registers[10] = 9;
  genesis_m68k_enter_stopped_state(w.get());
  const GenesisControlTransfer ws = genesis_runtime_retire_m68k_instruction(w.get(), 4u, kMain);
  check(ws.kind == GENESIS_STOP && ws.stop.diagnostic_category == GENESIS_DIAG_STOPPED_WITHOUT_WAKE_SOURCE,
        "STOP with an undeliverable H-interrupt as the only candidate source ends with stopped_without_wake_source");
  // Notes: nothing for a default run, a line when something could not be honored.
  FILE *tmp = std::tmpfile();
  genesis_runtime_write_notes(q.get(), 0, 0, tmp);
  genesis_runtime_write_notes(r.get(), 0, 0, tmp);
  std::rewind(tmp);
  char buffer[512] = {0};
  const size_t n = std::fread(buffer, 1, sizeof(buffer) - 1u, tmp);
  std::fclose(tmp);
  const char *first = std::strstr(buffer, "RUNTIME_NOTES");
  check(n > 0u && first != nullptr && std::strstr(first + 1, "RUNTIME_NOTES") == nullptr &&
            std::strstr(buffer, "\"hint_undelivered\":22") != nullptr,
        "a single notes line reports the dropped H-interrupts; a default run writes none");
}

void test_hint_stop_wake() {
  // STOP #$2000 (mask 0) with H-interrupt enabled: wakes at the first latch (line 9).
  auto r = make_runtime();
  install_hint_handler(*r);
  r->devices.vdp.registers[0] = 0x10;
  r->devices.vdp.registers[10] = 9;
  genesis_m68k_enter_stopped_state(r.get());
  const GenesisControlTransfer t = genesis_runtime_retire_m68k_instruction(r.get(), 4u, kMain);
  check(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == kHint &&
            r->scheduler.master_ticks / GENESIS_NTSC_MASTER_TICKS_PER_LINE == 9u,
        "STOP wakes on the H-interrupt at its scanline");
  // STOP #$2400 (mask 4) with only the H-interrupt as a source cannot wake: explicit diagnostic, no spinning.
  auto m = make_runtime();
  install_hint_handler(*m);
  m->sr = 0x2400u;
  m->devices.vdp.registers[0] = 0x10;
  m->devices.vdp.registers[10] = 9;
  genesis_m68k_enter_stopped_state(m.get());
  const GenesisControlTransfer s = genesis_runtime_retire_m68k_instruction(m.get(), 4u, kMain);
  check(s.kind == GENESIS_STOP && s.stop.diagnostic_category == GENESIS_DIAG_STOPPED_WITHOUT_WAKE_SOURCE,
        "STOP with a mask the H-interrupt cannot pass and no other source ends with stopped_without_wake_source");
  // STOP #$2400 with VBlank enabled keeps the pre-existing single-jump wake at the next onset: the timing is exactly what an
  // identical machine without any H-interrupt configuration produces.
  auto make_vblank_stop = [](bool hint_enabled) {
    auto v = make_runtime();
    install_hint_handler(*v);
    v->sr = 0x2400u;
    v->irq6_handler_entry = kVint;
    v->irq6_handler_present = 1u;
    v->devices.vdp.registers[0] = hint_enabled ? 0x10 : 0x00;
    v->devices.vdp.registers[1] = 0x24;
    v->devices.vdp.registers[10] = 9;
    genesis_m68k_enter_stopped_state(v.get());
    return v;
  };
  auto with_hint = make_vblank_stop(true);
  auto without_hint = make_vblank_stop(false);
  const GenesisControlTransfer w = genesis_runtime_retire_m68k_instruction(with_hint.get(), 4u, kMain);
  const GenesisControlTransfer x = genesis_runtime_retire_m68k_instruction(without_hint.get(), 4u, kMain);
  check(w.kind == GENESIS_CONTINUE_AT_PC && w.next_pc == kVint && x.next_pc == kVint &&
            with_hint->scheduler.master_ticks == without_hint->scheduler.master_ticks &&
            with_hint->scheduler.master_ticks >= GENESIS_NTSC_VBLANK_ONSET_TICK,
        "STOP with a mask that blocks level 4 still wakes at the VBlank onset with exactly the pre-H-interrupt timing");
}

// ---- VDP status register: HBlank and field-parity bits -------------------------------------------------------------
uint32_t read_status_word(GenesisRuntime &r) {
  uint32_t value = 0xDEADBEEFu;
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&r, 0xC00004, GENESIS_ACCESS_WORD, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK, "VDP status read is routed");
  return value;
}

void test_status_hblank_and_field_bits() {
  const uint64_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE;
  auto r = make_runtime();
  r->devices.vdp.registers[12] = 0x81;  // H40
  // Documented behavior (the flag guest code polls to wait for horizontal blanking): clear early in the line, set during the
  // blanking window, clear again at the very end; the window differs between H40 and H32.
  r->scheduler.master_ticks = 10ull * line + 100u;
  check((read_status_word(*r) & 0x0004u) == 0u, "HBlank flag clear at the start of a line");
  check((read_status_word(*r) & 0x0200u) != 0u && (read_status_word(*r) & 0x0100u) == 0u, "the write FIFO reads empty (bit 9 set, bit 8 clear): writes are applied at once, and guest code polls bit 9 before its control-port bursts");
  r->scheduler.master_ticks = 10ull * line + 500u;
  check((read_status_word(*r) & 0x0004u) != 0u, "HBlank flag set inside the H40 blanking window");
  r->scheduler.master_ticks = 10ull * line + 900u;
  check((read_status_word(*r) & 0x0004u) == 0u, "HBlank flag clear after the H40 blanking window");
  r->devices.vdp.registers[12] = 0x00;  // H32
  r->scheduler.master_ticks = 10ull * line + 270u;
  check((read_status_word(*r) & 0x0004u) == 0u, "H32 window starts later than H40's");
  r->scheduler.master_ticks = 10ull * line + 500u;
  check((read_status_word(*r) & 0x0004u) != 0u, "HBlank flag set inside the H32 blanking window");
  // A guest polling loop `wait until bit 2 is set` terminates by virtue of instruction time alone.
  auto p = make_runtime();
  p->devices.vdp.registers[12] = 0x81;
  unsigned guard = 0;
  uint32_t pc = kMain;
  while ((read_status_word(*p) & 0x0004u) == 0u && guard++ < 2000u) pc = genesis_runtime_retire_m68k_instruction(p.get(), 12u, pc).next_pc;
  check(guard < 2000u, "polling the HBlank status bit with instruction time reaches the blanking window within a line");

  // Field parity (status bit 4) toggles every frame only while interlaced (LSM0 set).
  auto f = make_runtime();
  f->devices.vdp.registers[12] = 0x87;  // H40 + interlace mode 2
  f->scheduler.master_ticks = 100;
  const uint32_t even = read_status_word(*f) & 0x0010u;
  f->scheduler.master_ticks = GENESIS_NTSC_MASTER_TICKS_PER_FRAME + 100u;
  const uint32_t odd = read_status_word(*f) & 0x0010u;
  f->scheduler.master_ticks = 2ull * GENESIS_NTSC_MASTER_TICKS_PER_FRAME + 100u;
  const uint32_t even2 = read_status_word(*f) & 0x0010u;
  check(even == 0u && odd == 0x0010u && even2 == 0u, "interlaced: the odd-field flag alternates every frame, deterministically from guest time");
  auto n = make_runtime();
  n->devices.vdp.registers[12] = 0x81;
  n->scheduler.master_ticks = GENESIS_NTSC_MASTER_TICKS_PER_FRAME + 100u;
  check((read_status_word(*n) & 0x0010u) == 0u, "non-interlaced: the odd-field flag stays clear");
}


// Exact edges of the horizontal-blanking window (master ticks from the start of a line): H40 [228, 872), H32 [280, 860). Both sides of each edge,
// through WORD and BYTE status reads (bit 2 lives in the low byte, so the odd-address BYTE read carries it and the even-address one never does).
uint32_t read_status_byte(GenesisRuntime &r, uint32_t address) {
  uint32_t value = 0xDEADBEEFu;
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&r, address, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK, "VDP status BYTE read is routed");
  return value;
}

void test_hblank_exact_edges() {
  const uint64_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE;
  const struct { unsigned reg12; uint64_t start, end; const char *name; } modes[] = {{0x81u, 228u, 872u, "H40"}, {0x00u, 280u, 860u, "H32"}};
  for (const auto &mode : modes) {
    auto r = make_runtime();
    r->devices.vdp.registers[12] = (uint16_t)mode.reg12;
    const struct { uint64_t offset; bool blank; } probes[] = {{0u, false}, {mode.start - 1u, false}, {mode.start, true}, {mode.start + 1u, true},
                                                                {mode.end - 1u, true}, {mode.end, false}, {mode.end + 1u, false}, {line - 1u, false}};
    for (const auto &probe : probes) {
      for (const uint64_t base : {0ull, 7ull, 223ull, 261ull}) {  // the window is a property of the position inside every line (also in VBlank)
        r->scheduler.master_ticks = base * line + probe.offset;
        const bool word = (read_status_word(*r) & 0x0004u) != 0u;
        const bool low_byte = (read_status_byte(*r, 0xC00005u) & 0x04u) != 0u;
        const bool high_byte = (read_status_byte(*r, 0xC00004u) & 0x04u) != 0u;
        char message[160];
        std::snprintf(message, sizeof(message), "%s HBlank flag at line %llu + %llu ticks: WORD and odd-address BYTE reads agree with the window", mode.name,
                      (unsigned long long)base, (unsigned long long)probe.offset);
        check(word == probe.blank && low_byte == probe.blank, message);
        check(!high_byte, "the even-address (high byte) status read never carries the HBlank bit");
      }
    }
  }
  // Reserved width selections fall to the H32 window only where the hardware would (RS0 alone is not H40).
  auto odd = make_runtime();
  odd->devices.vdp.registers[12] = 0x80u;
  odd->scheduler.master_ticks = 3ull * line + 240u;
  check((read_status_word(*odd) & 0x0004u) == 0u, "a width selection that is not H40 uses the H32 window (240 is before its start)");
}

// ---- region ------------------------------------------------------------------------------------------------------
void set_env(const char *name, const char *value) {
#if defined(_WIN32)
  _putenv_s(name, value != nullptr ? value : "");
#else
  if (value != nullptr) setenv(name, value, 1);
  else unsetenv(name);
#endif
}

uint32_t read_version(GenesisRuntime &r) {
  uint32_t value = 0xDEADBEEFu;
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&r, SEGARECOMP_GENESIS_CONTROLLER_VERSION_BYTE_ADDRESS, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK,
        "version register byte read is routed");
  return value;
}

GenesisControlTransfer one_step_dispatch(GenesisRuntime *r) { return genesis_runtime_retire_m68k_instruction(r, 4u, r->pc + 2u); }

void test_region_profiles_and_version_register() {
  // Distinct, hardware-encoded values: bit7 overseas, bit6 PAL, bit5 no expansion unit.
  check(segarecomp_genesis_region_version_value(SEGARECOMP_GENESIS_REGION_JAPAN_NTSC) == 0x20u, "Japan NTSC version register = 0x20 (domestic, 60 Hz)");
  check(segarecomp_genesis_region_version_value(SEGARECOMP_GENESIS_REGION_USA_NTSC) == 0xA0u, "USA NTSC version register = 0xA0 (overseas, 60 Hz)");
  check(segarecomp_genesis_region_version_value(SEGARECOMP_GENESIS_REGION_EUROPE_PAL) == 0xE0u, "Europe PAL version register = 0xE0 (overseas, 50 Hz)");
  check(SEGARECOMP_GENESIS_CONTROLLER_VERSION_POLICY_VALUE == segarecomp_genesis_region_version_value(SEGARECOMP_GENESIS_REGION_USA_NTSC),
        "the historical policy value is exactly the USA NTSC profile (default compatibility)");
  check(segarecomp_genesis_region_is_selectable(SEGARECOMP_GENESIS_REGION_JAPAN_NTSC) && segarecomp_genesis_region_is_selectable(SEGARECOMP_GENESIS_REGION_USA_NTSC) &&
            segarecomp_genesis_region_is_selectable(SEGARECOMP_GENESIS_REGION_EUROPE_PAL) && !segarecomp_genesis_region_is_selectable(3u),
        "the three known profiles are selectable; an unknown profile value is not");
  check(segarecomp_genesis_region_runtime_hz(SEGARECOMP_GENESIS_REGION_EUROPE_PAL) == 60u && segarecomp_genesis_region_hardware_hz(SEGARECOMP_GENESIS_REGION_EUROPE_PAL) == 50u &&
            segarecomp_genesis_region_runtime_hz(SEGARECOMP_GENESIS_REGION_USA_NTSC) == segarecomp_genesis_region_hardware_hz(SEGARECOMP_GENESIS_REGION_USA_NTSC) &&
            segarecomp_genesis_region_runtime_hz(SEGARECOMP_GENESIS_REGION_JAPAN_NTSC) == segarecomp_genesis_region_hardware_hz(SEGARECOMP_GENESIS_REGION_JAPAN_NTSC),
        "PAL is an approximation: it runs at 60 Hz while its real hardware is 50 Hz; NTSC profiles match their hardware");

  set_env("SEGARECOMP_GENESIS_REGION", nullptr);
  auto d = make_runtime();
  check(read_version(*d) == 0xA0u, "a zero-initialized runtime is the USA NTSC console (default behavior preserved)");

  for (unsigned profile = 0; profile < 3u; ++profile) {
    auto r = make_runtime();
    check(genesis_runtime_set_region(r.get(), profile) == 0, "region selection accepted before the guest starts");
    check(read_version(*r) == segarecomp_genesis_region_version_value(profile), "the configured profile determines the version register");
  }
  auto bad = make_runtime();
  check(genesis_runtime_set_region(bad.get(), 3u) == -1 && bad->region_profile == 0u, "an unknown profile is rejected without changing the console");
  auto late = make_runtime();
  (void)genesis_runtime_retire_m68k_instruction(late.get(), 4u, kMain);
  check(genesis_runtime_set_region(late.get(), 1u) == -1 && late->region_profile == 0u, "the region cannot change once the guest has started (stable for the whole run)");

  unsigned p = 99;
  check(genesis_region_profile_from_name("Japan", &p) == 0 && p == 1u && genesis_region_profile_from_name("ntsc-u", &p) == 0 && p == 0u &&
            genesis_region_profile_from_name("PAL", &p) == 0 && p == 2u && genesis_region_profile_from_name("mars", &p) == -1,
        "region names parse (case-insensitive aliases) and unknown names are rejected");
  check(std::strcmp(genesis_region_profile_name(1), "japan") == 0 && std::strcmp(genesis_region_profile_name(0), "usa") == 0 &&
            std::strcmp(genesis_region_profile_name(2), "europe") == 0,
        "stable profile names");

  // Selection through the runner's environment variable (the existing launcher channel).
  set_env("SEGARECOMP_GENESIS_REGION", "japan");
  auto j = make_runtime();
  const GenesisControlTransfer jr = genesis_runtime_run(j.get(), one_step_dispatch, 3u);
  check(jr.kind == GENESIS_RUNNER_RESOURCE_LIMIT && j->region_profile == 1u && read_version(*j) == 0x20u,
        "SEGARECOMP_GENESIS_REGION=japan selects the Japan NTSC console before the first step");
  set_env("SEGARECOMP_GENESIS_REGION", "pal");
  auto pal = make_runtime();
  const GenesisControlTransfer pr = genesis_runtime_run(pal.get(), one_step_dispatch, 3u);
  check(pr.kind == GENESIS_RUNNER_RESOURCE_LIMIT && pal->region_profile == 2u && read_version(*pal) == 0xE0u && pal->scheduler.master_ticks != 0u,
        "a PAL console is admitted: the guest reads the PAL version register (0xE0) and runs on the 60 Hz schedule (50 Hz is not implemented)");
  {  // a PAL run's notes state BOTH the timing the machine ran and the real console's, so it is never read as 50 Hz-accurate
    FILE *notes = std::tmpfile();
    genesis_runtime_write_notes(pal.get(), 0, 0, notes);
    std::rewind(notes);
    char text[512] = {0};
    const size_t got = std::fread(text, 1, sizeof(text) - 1u, notes);
    std::fclose(notes);
    check(got > 0u && std::strstr(text, "\"region\":\"europe\"") != nullptr && std::strstr(text, "\"runtime_hz\":60") != nullptr &&
              std::strstr(text, "\"hardware_hz\":50") != nullptr,
          "PAL RUNTIME_NOTES report runtime_hz 60 and hardware_hz 50");
  }
  set_env("SEGARECOMP_GENESIS_REGION", "mars");
  auto unk = make_runtime();
  const GenesisControlTransfer ur = genesis_runtime_run(unk.get(), one_step_dispatch, 3u);
  check(ur.kind == GENESIS_STOP && ur.stop.diagnostic_category == GENESIS_DIAG_UNSUPPORTED_REGION_TIMING && unk->scheduler.master_ticks == 0u,
        "an unrecognized region name fails closed");
  set_env("SEGARECOMP_GENESIS_REGION", "auto");
  auto a = make_runtime();
  check(genesis_runtime_run(a.get(), one_step_dispatch, 3u).kind == GENESIS_RUNNER_RESOURCE_LIMIT && a->region_profile == 0u, "auto keeps the default USA NTSC console");
  set_env("SEGARECOMP_GENESIS_REGION", "japan");
  auto host_wins = make_runtime();
  check(genesis_runtime_set_region(host_wins.get(), 0u) == 0 && genesis_runtime_run(host_wins.get(), one_step_dispatch, 3u).kind == GENESIS_RUNNER_RESOURCE_LIMIT &&
            host_wins->region_profile == 0u,
        "an explicit host selection outranks the environment");
  // The build-time materialization pass steps the runtime without genesis_runtime_run; it must configure the same console.
  set_env("SEGARECOMP_GENESIS_REGION", "japan");
  auto pass = make_runtime();
  GenesisControlTransfer none = {};
  check(genesis_runtime_configure_run(pass.get(), &none) == 0 && pass->region_profile == 1u && read_version(*pass) == 0x20u,
        "the configure-run seam selects the environment region for runners that bypass genesis_runtime_run");
  set_env("SEGARECOMP_GENESIS_REGION", "mars");
  auto pass_bad = make_runtime();
  GenesisControlTransfer refusal = {};
  check(genesis_runtime_configure_run(pass_bad.get(), &refusal) == 1 && refusal.kind == GENESIS_STOP &&
            refusal.stop.diagnostic_category == GENESIS_DIAG_UNSUPPORTED_REGION_TIMING,
        "the configure-run seam refuses an unrecognized region with the typed stop");
  set_env("SEGARECOMP_GENESIS_REGION", nullptr);
}

// A synthetic "cartridge" whose own code performs the classic region check: it reads the hardware version register and
// compares the overseas bit with what its header declares. The image is identical for every profile; only the configured
// console differs. d0 receives 1 (accepted), 2 (the cartridge's own region-lockout screen).
uint32_t g_header_overseas = 0;  // header declares a domestic-only cartridge
GenesisControlTransfer region_check_game(GenesisRuntime *r) {
  if (r->pc == 0x200u) {
    uint32_t version = 0;
    GenesisRuntimeStop stop{};
    if (genesis_route_access(r, SEGARECOMP_GENESIS_CONTROLLER_VERSION_BYTE_ADDRESS, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &version, &stop) != GENESIS_ACCESS_OK)
      return genesis_internal_dispatch_inconsistency_stop(r);
    const uint32_t console_overseas = (version & SEGARECOMP_GENESIS_VERSION_OVERSEAS_BIT) != 0u ? 1u : 0u;
    return genesis_runtime_retire_m68k_instruction(r, 20u, console_overseas == g_header_overseas ? 0x300u : 0x400u);
  }
  GenesisControlTransfer done{};
  done.kind = GENESIS_COMPLETE;
  r->d[0] = r->pc == 0x300u ? 1u : 2u;
  return done;
}

void test_region_sensitive_guest_branches() {
  set_env("SEGARECOMP_GENESIS_REGION", nullptr);
  g_header_overseas = 0;  // a domestic (Japan-only) cartridge
  auto jp = make_runtime();
  check(genesis_runtime_set_region(jp.get(), SEGARECOMP_GENESIS_REGION_JAPAN_NTSC) == 0, "select Japan NTSC");
  const GenesisControlTransfer a = genesis_runtime_run(jp.get(), region_check_game, 16u);
  check(a.kind == GENESIS_COMPLETE && jp->d[0] == 1u, "Japan NTSC console: the domestic cartridge's own region check passes (no ROM change)");
  auto us = make_runtime();
  const GenesisControlTransfer b = genesis_runtime_run(us.get(), region_check_game, 16u);
  check(b.kind == GENESIS_COMPLETE && us->d[0] == 2u,
        "USA NTSC console: the same image reaches its own lockout screen -- a normal guest outcome, not an internal failure");
  g_header_overseas = 1;  // an overseas cartridge
  auto us2 = make_runtime();
  check(genesis_runtime_run(us2.get(), region_check_game, 16u).kind == GENESIS_COMPLETE && us2->d[0] == 1u, "USA NTSC console accepts an overseas cartridge");
  auto jp2 = make_runtime();
  (void)genesis_runtime_set_region(jp2.get(), SEGARECOMP_GENESIS_REGION_JAPAN_NTSC);
  check(genesis_runtime_run(jp2.get(), region_check_game, 16u).kind == GENESIS_COMPLETE && jp2->d[0] == 2u, "Japan NTSC console reports its own lockout for an overseas-only image");
}

// ---- controllers ---------------------------------------------------------------------------------------------------
uint32_t read_port(GenesisRuntime &r, uint32_t address) {
  uint32_t value = 0xDEADBEEFu;
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&r, address, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK, "controller data port read is routed");
  return value;
}
void write_port(GenesisRuntime &r, uint32_t address, uint32_t value) {
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&r, address, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, &value, &stop) == GENESIS_ACCESS_OK, "controller port write is routed");
}

// Two startup-probe shapes real cartridges use (one Moonwalker revision): the WORD read of the version register's even address
// (`move.w $A10000,d0; andi.w #$0F00,d0` -> no TMSS) and PSG silence bytes written to an EVEN PSG-window address.
void test_startup_probe_shapes() {
  auto r = make_runtime();
  uint32_t value = 0xDEADBEEFu;
  GenesisRuntimeStop stop{};
  check(genesis_route_access(r.get(), 0x00A10000u, GENESIS_ACCESS_WORD, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK && value == 0x00A0u,
        "WORD read of $A10000 = version in the low byte, even lane 0 (the 0x0F00 TMSS probe sees no TMSS)");
  check(genesis_runtime_set_region(r.get(), 1u) == 0, "japan region set");
  check(genesis_route_access(r.get(), 0x00A10000u, GENESIS_ACCESS_WORD, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK && value == 0x0020u,
        "the WORD version read follows the configured region");
  // Neighbouring shapes of the version register stay fail-closed: only the WORD read of the even address is the added probe shape.
  {
    const struct { uint32_t address; GenesisAccessWidth width; GenesisAccessDirection direction; const char *what; } neighbours[] = {
        {0x00A10000u, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, "BYTE read of the even address $A10000"},
        {0x00A10000u, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, "WORD write of $A10000"},
        {0x00A10000u, GENESIS_ACCESS_LONG, GENESIS_ACCESS_READ, "LONG read of $A10000"},
        {0x00A10001u, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, "BYTE write of the read-only version register $A10001"},
        {0x00A10001u, GENESIS_ACCESS_WORD, GENESIS_ACCESS_READ, "WORD read at the odd address $A10001"},
    };
    for (const auto &n : neighbours) {
      uint32_t v = 0xCAFEu;
      GenesisRuntimeStop s{};
      check(genesis_route_access(r.get(), n.address, n.width, n.direction, &v, &s) == GENESIS_ACCESS_FAIL,
            (std::string("fail closed: ") + n.what).c_str());
    }
  }
  value = 0x9Fu;
  check(genesis_route_access(r.get(), 0x00C00010u, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, &value, &stop) == GENESIS_ACCESS_OK,
        "a BYTE write to the even PSG-window address $C00010 is accepted (and discarded)");
  check(genesis_route_access(r.get(), 0x00C00010u, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, &value, &stop) == GENESIS_ACCESS_FAIL,
        "a WORD write there is still not a PSG access");
}

void test_independent_player_ports() {
  auto r = make_runtime();
  // TH pins are outputs (CTRL1/CTRL2 bit 6 = 1); DATA bit 6 selects the TH level.
  write_port(*r, 0xA10009, 0x40);
  write_port(*r, 0xA1000B, 0x40);
  write_port(*r, 0xA10003, 0x40);
  write_port(*r, 0xA10005, 0x40);
  genesis_runtime_set_pad1(r.get(), GENESIS_PAD_UP | GENESIS_PAD_A);
  genesis_runtime_set_pad2(r.get(), GENESIS_PAD_DOWN | GENESIS_PAD_START);
  // TH = 1: "?1CBRLDU": 0x40 | active-low (C B R L D U). P1 pressed Up; P2 pressed Down.
  check(read_port(*r, 0xA10003) == 0x7Eu, "Player 1, TH=1: only Up is pressed (0x7E)");
  check(read_port(*r, 0xA10005) == 0x7Du, "Player 2, TH=1: only Down is pressed (0x7D), independent of Player 1");
  // TH = 0: "?0SA00DU": Player 1 holds Up and A, Player 2 holds Down and Start.
  write_port(*r, 0xA10003, 0x00);
  write_port(*r, 0xA10005, 0x00);
  check(read_port(*r, 0xA10003) == 0x22u, "Player 1, TH=0: Up and A pressed (0x22)");
  check(read_port(*r, 0xA10005) == 0x11u, "Player 2, TH=0: Down and Start pressed (0x11)");
  // Changing one pad never changes the other port.
  genesis_runtime_set_pad2(r.get(), 0);
  check(read_port(*r, 0xA10003) == 0x22u && read_port(*r, 0xA10005) == 0x33u, "releasing Player 2 leaves Player 1 untouched; a released port reads all-released");
  genesis_runtime_set_pad1(r.get(), 0);
  genesis_runtime_set_pad2(r.get(), GENESIS_PAD_B | GENESIS_PAD_C | GENESIS_PAD_LEFT | GENESIS_PAD_RIGHT);
  write_port(*r, 0xA10003, 0x40);
  write_port(*r, 0xA10005, 0x40);
  check(read_port(*r, 0xA10003) == 0x7Fu && read_port(*r, 0xA10005) == 0x43u, "Player 2 B/C/Left/Right at TH=1 (0x43) while Player 1 is released (0x7F)");
  genesis_runtime_set_pad1(nullptr, 1);  // null-safe host calls
  genesis_runtime_set_pad2(nullptr, 1);
}
}  // namespace

// ---- VDP HV counter ($C00008-$C0000F) -------------------------------------------------------------------------------
bool read_hv(GenesisRuntime &r, uint32_t address, GenesisAccessWidth width, uint32_t *value) {
  GenesisRuntimeStop stop{};
  *value = 0xDEADBEEFu;
  return genesis_route_access(&r, address, width, GENESIS_ACCESS_READ, value, &stop) == GENESIS_ACCESS_OK;
}

// A host whose vertical blank is not at the Genesis product's phase (NTSC Sega CD): the V counter and status bit 3 change at ITS onset.
void test_host_vblank_phase() {
  const uint64_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE, frame = GENESIS_NTSC_MASTER_TICKS_PER_FRAME;
  auto r = make_runtime();
  uint32_t v = 0, status = 0;
  r->devices.vdp.registers[1] = 0x04;
  r->devices.vdp.registers[12] = 0x81;
  r->video.onset_phase = 7 * line + 123;
  r->scheduler.master_ticks = frame + r->video.onset_phase;
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_BYTE, &v) && v == 0xE0u, "V counter is 224 at the host's blanking onset");
  check(read_hv(*r, 0xC00004, GENESIS_ACCESS_WORD, &status) && (status & 8u) != 0u, "status bit 3 is set at the host's blanking onset");
  r->scheduler.master_ticks -= line;
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_BYTE, &v) && v == 0xDFu, "V counter is 223 one line before the host's blanking onset");
  check(read_hv(*r, 0xC00004, GENESIS_ACCESS_WORD, &status) && (status & 8u) == 0u, "status bit 3 is clear one line before the host's blanking onset");
}

void test_hv_counter() {
  const uint64_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE;
  auto r = make_runtime();
  uint32_t value = 0;
  r->devices.vdp.registers[1] = 0x04;   // Mega Drive display mode, 224 lines
  r->devices.vdp.registers[12] = 0x81;  // H40
  r->scheduler.master_ticks = 10ull * line;
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &value) && value == 0x0AA5u, "HV word read: line 10, line origin (H40 $A5)");
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_BYTE, &value) && value == 0x0Au, "HV BYTE read of the V counter lane");
  check(read_hv(*r, 0xC00009, GENESIS_ACCESS_BYTE, &value) && value == 0xA5u, "HV BYTE read of the H counter lane");
  check(read_hv(*r, 0xC0000C, GENESIS_ACCESS_WORD, &value) && value == 0x0AA5u, "HV counter mirrors through $C0000F");
  check(!read_hv(*r, 0xC00008, GENESIS_ACCESS_LONG, &value), "a LONG HV counter read stays fail-closed");
  check(!read_hv(*r, 0xC00009, GENESIS_ACCESS_WORD, &value), "an odd-address WORD HV counter read stays fail-closed");
  // Independent reference: Genesis Plus GX core/hvc.h cycle2hc32 / cycle2hc40 sampled at every counter discontinuity, both sides of
  // the span where the H40 pixel clock changes (right blanking .. left blanking), the line start and the line end.
  struct HSample { uint32_t tick; uint32_t h; };
  static const HSample h40_samples[] = {{0,0xA5}, {1,0xA5}, {15,0xA5}, {16,0xA6}, {31,0xA6}, {32,0xA7}, {47,0xA7}, {48,0xA8}, {271,0xB5}, {272,0xB6}, {279,0xB6}, {280,0xE4}, {287,0xE4}, {288,0xE5}, {303,0xE5}, {304,0xE6}, {320,0xE6}, {321,0xE7}, {340,0xE7}, {341,0xE8}, {360,0xE8}, {361,0xE9}, {380,0xE9}, {381,0xEA}, {398,0xEA}, {399,0xEB}, {418,0xEB}, {419,0xEC}, {438,0xEC}, {439,0xED}, {458,0xED}, {459,0xEE}, {477,0xEE}, {478,0xEF}, {496,0xEF}, {497,0xF0}, {516,0xF0}, {517,0xF1}, {536,0xF1}, {537,0xF2}, {556,0xF2}, {557,0xF3}, {574,0xF3}, {575,0xF4}, {594,0xF4}, {595,0xF5}, {614,0xF5}, {615,0xF6}, {634,0xF6}, {635,0xF7}, {651,0xF7}, {652,0xF8}, {779,0xFF}, {780,0x00}, {2827,0x7F}, {2828,0x80}, {3419,0xA4}};
  static const HSample h32_samples[] = {{0,0x85}, {1,0x85}, {19,0x85}, {20,0x86}, {39,0x86}, {40,0x87}, {59,0x87}, {60,0x88}, {299,0x93}, {300,0xE9}, {759,0xFF}, {760,0x00}, {3319,0x7F}, {3320,0x80}, {3419,0x84}};
  for (int h40 = 0; h40 < 2; ++h40) {
    r->devices.vdp.registers[12] = h40 ? 0x81 : 0x00;
    const HSample *samples = h40 ? h40_samples : h32_samples;
    const size_t count = h40 ? sizeof(h40_samples) / sizeof(h40_samples[0]) : sizeof(h32_samples) / sizeof(h32_samples[0]);
    for (size_t i = 0; i < count; ++i) {
      r->scheduler.master_ticks = 10ull * line + samples[i].tick;
      check(read_hv(*r, 0xC00009, GENESIS_ACCESS_BYTE, &value) && value == samples[i].h,
            h40 ? "H40 H counter matches the reference table" : "H32 H counter matches the reference table");
      check(read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &value) && value == (0x0A00u | samples[i].h),
            "WORD and BYTE lanes agree on the same sample");
    }
  }
  // V counter: increments at the line origin, $00-$EA then $E5-$FF over the 262-line frame, and wraps with the frame.
  r->devices.vdp.registers[12] = 0x81;
  r->scheduler.master_ticks = 234ull * line + (line - 1u);
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_BYTE, &value) && value == 0xEAu, "V counter is $EA through the end of line 234");
  r->scheduler.master_ticks = 235ull * line;
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_BYTE, &value) && value == 0xE5u, "V counter continues at $E5 on line 235");
  r->scheduler.master_ticks = 261ull * line + (line - 1u);
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &value) && value == 0xFFA4u, "last tick of the frame: V $FF, H40 $A4");
  r->scheduler.master_ticks = GENESIS_NTSC_MASTER_TICKS_PER_FRAME;
  check(read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &value) && value == 0x00A5u, "the next frame restarts at V $00, H40 $A5");
  r->scheduler.master_ticks = 3ull * GENESIS_NTSC_MASTER_TICKS_PER_FRAME + 5ull * line + 100ull;
  {
    uint32_t again = 0;
    check(read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &value) && read_hv(*r, 0xC00008, GENESIS_ACCESS_WORD, &again) && value == again,
          "a read never advances guest time: repeated reads are identical");
  }
  // Not modeled, so fail-closed: the HV latch (register #0 bit 1), interlace (register #12 bits 1-2), the 240-line mode
  // (register #1 bit 3), Master System mode 4 (register #1 bit 2 clear) and a mixed width selection (one of register #12 bits 7/0).
  struct Unmodeled { int reg; uint16_t value; const char *why; };
  static const Unmodeled unmodeled[] = {{0, 0x0002, "HV latch"}, {12, 0x0086, "interlace"}, {12, 0x0084, "interlace mode 2 with H32"},
                                         {1, 0x000C, "240-line mode"}, {1, 0x0000, "mode 4"}, {12, 0x0001, "mixed width: RS1 only"},
                                         {12, 0x0080, "mixed width: RS0 only"},
                                         {12, 0x0020, "forced HSYNC (reg12=0x20), H32 width"}, {12, 0x00A1, "forced HSYNC (reg12=0xA1), H40 width"}};
  for (const auto &u : unmodeled) {
    auto fresh = make_runtime();
    fresh->devices.vdp.registers[1] = 0x04;
    fresh->devices.vdp.registers[12] = 0x81;
    fresh->devices.vdp.registers[u.reg] = u.value;
    check(!read_hv(*fresh, 0xC00008, GENESIS_ACCESS_WORD, &value), u.why);
    check(!read_hv(*fresh, 0xC00009, GENESIS_ACCESS_BYTE, &value), u.why);
  }
  // Supported neighbours that are not part of the width/mode selection leave the counter unchanged (shadow/highlight, window bits).
  {
    auto fresh = make_runtime();
    fresh->devices.vdp.registers[1] = 0x64;   // display + vblank interrupt enable + M5
    fresh->devices.vdp.registers[12] = 0x89;  // H40 + shadow/highlight
    fresh->scheduler.master_ticks = 10ull * line;
    check(read_hv(*fresh, 0xC00008, GENESIS_ACCESS_WORD, &value) && value == 0x0AA5u, "shadow/highlight and display-enable bits do not change the counter");
  }
}

int main() {
  test_hint_counter_schedule();
  test_hint_enable_gating_and_latch();
  test_hint_sr_mask_and_priority();
  test_hint_missing_handler_policy();
  test_hint_stop_wake();
  test_status_hblank_and_field_bits();
  test_hv_counter();
  test_host_vblank_phase();
  test_hblank_exact_edges();
  test_region_profiles_and_version_register();
  test_region_sensitive_guest_branches();
  test_startup_probe_shapes();
  test_independent_player_ports();
  if (failures != 0) std::printf("%d check(s) failed\n", failures);
  return failures == 0 ? 0 : 1;
}
