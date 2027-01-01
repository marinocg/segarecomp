// SEG-007-T254: viewer core tests with fake clock/sleeper/presenter; never waits on real time.
#include "viewer.h"
#include "vdp_render.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool v, const char *m) { if (!v) { std::printf("FAIL: %s\n", m); ++failures; } }

uint32_t g_limit = 0, g_count = 0;
GenesisControlTransfer dispatch_fn(GenesisRuntime *r) {
  if (g_count++ >= g_limit) { GenesisControlTransfer t{}; t.kind = GENESIS_COMPLETE; return t; }
  return genesis_runtime_retire_m68k_instruction(r, 6400u, r->pc + 2u);
}

void setup(GenesisRuntime &r) {
  r.pc = 0x200u; r.sr = 0x2000u;
  uint16_t *g = r.devices.vdp.registers;
  g[1] = 0x44; g[2] = 0x30; g[4] = 0x04; g[5] = 0x28; g[11] = 0x04; g[12] = 0x81; g[16] = 0x01;
  r.devices.vdp.cram[0] = 0x0Eu;
}

struct Obs { GenesisFrameArtifact frame; GenesisLiveFrameObserver o; };
void attach(Obs &s, GenesisRuntime &r) {
  std::memset(&s, 0, sizeof(s));
  s.o.producer = genesis_vdp_produce_frame; s.o.latest = &s.frame; r.live_frame_observer = &s.o;
}

struct Fake {
  uint64_t now = 0; std::vector<uint64_t> sleeps; int closed_after = -1, polls = 0, presents = 0;
  int fail_present = 0; int use_pad = 0; int use_after = 0; int after_calls = 0; uint8_t pad = 0; std::vector<uint64_t> advance; size_t ai = 0;
};
uint64_t f_now(void *c) { auto *f = (Fake *)c; uint64_t n = f->now; if (f->ai < f->advance.size()) f->now += f->advance[f->ai++]; return n; }
void f_sleep(void *c, uint64_t ns) { auto *f = (Fake *)c; f->sleeps.push_back(ns); f->now += ns; }
int f_present(void *c, const GenesisFrameArtifact *) { auto *f = (Fake *)c; ++f->presents; return f->fail_present; }
int f_closed(void *c) { auto *f = (Fake *)c; return f->closed_after >= 0 && f->polls++ >= f->closed_after; }
uint16_t f_pad(void *c) { return ((Fake *)c)->pad; }
uint16_t f_pad2(void *c) { return (uint8_t)(((Fake *)c)->pad ^ 0xFFu); }  // SEG-055: an independent, distinguishable Player 2 mask
void f_after(void *c, GenesisRuntime *) { ++((Fake *)c)->after_calls; }
GenesisViewerHost host(Fake &f) {
  return {&f, f_now, f_sleep, f_present, f_closed, f.use_pad ? f_pad : nullptr, f.use_after ? f_after : nullptr,
          f.use_pad ? f_pad2 : nullptr, nullptr, nullptr};
}

void pacer_tests() {
  Fake f; auto h = host(f); GenesisPacer p; genesis_pacer_init(&p, 0);
  uint64_t per = genesis_pacer_period_floor_ns();
  check(per == 16688154u, "NTSC period floor");
  check(genesis_pacer_wait(&p, &h) == 0 && f.sleeps.empty(), "first frame immediate");
  check(genesis_pacer_wait(&p, &h) == 0 && f.sleeps.size() == 1 && f.sleeps[0] == per, "early frame sleeps a full period to deadline");
  uint64_t t0 = f.now;
  f.now = t0 + 1000000u; // half-period early? on-time within the period
  size_t before = f.sleeps.size();
  check(genesis_pacer_wait(&p, &h) == 0 && f.sleeps.size() == before + 1, "sleeps accumulated deadline (no reset from wake)");
  // repeated late (within threshold): no sleep, deadline advances
  f.now += 2 * per; before = f.sleeps.size();
  check(genesis_pacer_wait(&p, &h) == 0 && f.sleeps.size() == before && p.resyncs == 0, "late within threshold: no sleep/resync");
  // stall beyond threshold: resync once, then paced from new base
  f.now += 100 * per;
  check(genesis_pacer_wait(&p, &h) == 0 && p.resyncs == 1, "late stall resyncs");
  before = f.sleeps.size();
  check(genesis_pacer_wait(&p, &h) == 0 && f.sleeps.size() == before + 1 && f.sleeps.back() <= per, "no catch-up burst after resync");
  // backwards clock fails closed, no mutation
  GenesisPacer snap = p; f.now = 0;
  check(genesis_pacer_wait(&p, &h) == -1 && std::memcmp(&snap, &p, sizeof(p)) == 0, "non-monotonic clock rejected");
  // unthrottled
  Fake g; auto hg = host(g); GenesisPacer u; genesis_pacer_init(&u, 1);
  for (int i = 0; i < 5; ++i) (void)genesis_pacer_wait(&u, &hg);
  check(g.sleeps.empty() && u.sleep_calls == 0, "unthrottled never sleeps");
  GenesisViewerHost bad = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  check(genesis_pacer_wait(&p, &bad) == -1 && genesis_pacer_wait(nullptr, &h) == -1, "null args fail");
}

void options_tests() {
  GenesisViewerOptions o; const char *a[] = {"--viewer-unthrottled", "--viewer-slice", "16"};
  check(genesis_viewer_options_parse(3, a, &o) == 0 && o.unthrottled && o.slice_dispatches == 16, "parse ok");
  const char *z[] = {"--viewer-slice", "0"}; check(genesis_viewer_options_parse(2, z, &o) == -1, "zero slice");
  const char *m[] = {"--viewer-slice"}; check(genesis_viewer_options_parse(1, m, &o) == -1, "missing value");
  const char *n[] = {"--viewer-slice", "12x"}; check(genesis_viewer_options_parse(2, n, &o) == -1, "malformed");
  const char *ov[] = {"--viewer-slice", "99999999999"}; check(genesis_viewer_options_parse(2, ov, &o) == -1, "overflow");
  check(genesis_viewer_options_parse(0, nullptr, &o) == 0 && !o.unthrottled && o.slice_dispatches == GENESIS_VIEWER_DEFAULT_SLICE, "defaults");
}

struct Run { GenesisRuntime r{}; Obs s; };
GenesisViewerResult go(Run &run, uint32_t slice, bool unthrottled, Fake &f, uint64_t total, uint32_t limit) {
  std::memset(&run.r, 0, sizeof(run.r)); setup(run.r); attach(run.s, run.r);
  g_count = 0; g_limit = limit;
  GenesisViewerOptions o{(uint8_t)unthrottled, slice}; auto h = host(f); GenesisPacer p; genesis_pacer_init(&p, unthrottled);
  return genesis_viewer_run(&run.r, dispatch_fn, &o, &h, &p, total);
}

void pad_tests() {
  GenesisViewerKeys k{};
  check(genesis_viewer_pad_from_keys(&k) == 0 && genesis_viewer_pad_from_keys(nullptr) == 0, "no keys -> released");
  k.up = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_UP, "up");
  k = {}; k.down = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_DOWN, "down");
  k = {}; k.left = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_LEFT, "left");
  k = {}; k.right = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_RIGHT, "right");
  k = {}; k.a = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_A, "a");
  k = {}; k.b = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_B, "b");
  k = {}; k.c = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_C, "c");
  k = {}; k.start = 1; check(genesis_viewer_pad_from_keys(&k) == GENESIS_PAD_START, "start");
  k = {}; k.right = 1; k.b = 1; k.start = 1;
  check(genesis_viewer_pad_from_keys(&k) == (GENESIS_PAD_RIGHT | GENESIS_PAD_B | GENESIS_PAD_START), "combination");
  Fake f; f.use_pad = 1; f.pad = GENESIS_PAD_A | GENESIS_PAD_UP; Run r;
  (void)go(r, 7, false, f, 1000000, 200);
  check(r.r.pad1 == (GENESIS_PAD_A | GENESIS_PAD_UP), "host pad reaches runtime");
  check(r.r.pad2 == (uint8_t)((GENESIS_PAD_A | GENESIS_PAD_UP) ^ 0xFFu) && r.r.pad2 != r.r.pad1,
        "Player 2 mask reaches the runtime independently of Player 1 (SEG-055)");
  Fake g; Run r2; (void)go(r2, 7, false, g, 1000000, 200);
  check(r2.r.pad1 == 0 && r2.r.pad2 == 0, "no callback -> both ports released");
}

/* SEG-154: after a restore (discontinuity) the guest reads what the host holds now, from its first instruction on: not what this process had committed before, until the
 * next frame onset. */
struct Restore { uint8_t pad = GENESIS_PAD_A; int iteration = 0; std::vector<uint16_t> seen; };
Restore *g_restore = nullptr;
void restore_tests() {
  Restore state; g_restore = &state;
  Run run; std::memset(&run.r, 0, sizeof(run.r)); setup(run.r); attach(run.s, run.r); g_count = 0; g_limit = 8;
  GenesisViewerOptions o{1, 1}; Fake f; GenesisViewerHost h = host(f);
  h.pad1 = [](void *) -> uint16_t { return g_restore->pad; };
  h.discontinuity = [](void *) -> int { if (++g_restore->iteration != 4) return 0; g_restore->pad = GENESIS_PAD_C; return 1; };
  GenesisPacer p; genesis_pacer_init(&p, 1);
  (void)genesis_viewer_run(&run.r, [](GenesisRuntime *r) { g_restore->seen.push_back(r->pad1); return dispatch_fn(r); }, &o, &h, &p, 100);
  check(run.r.virtual_frame_count == 0u && state.seen.size() > 4u && state.seen[2] == GENESIS_PAD_A && state.seen[3] == GENESIS_PAD_C, "a restored machine reads the host's current pad at once, inside the frame");
  g_restore = nullptr;
}

void run_tests() {
  Fake a, b, c; Run ra, rb, rc;
  auto x = go(ra, 7, false, a, 1000000, 200);
  auto y = go(rb, 100000, true, b, 1000000, 200);
  check(x.outcome == GENESIS_VIEWER_GUEST_COMPLETE && y.outcome == GENESIS_VIEWER_GUEST_COMPLETE, "guest complete");
  ra.r.live_frame_observer = nullptr; rb.r.live_frame_observer = nullptr;
  check(std::memcmp(&ra.r, &rb.r, sizeof(ra.r)) == 0, "sliced vs unsliced guest state identical");
  check(ra.s.o.sequence == rb.s.o.sequence && std::memcmp(&ra.s.frame, &rb.s.frame, sizeof(ra.s.frame)) == 0, "frame artifacts identical");
  check(x.slices > y.slices && b.sleeps.empty(), "slices resume; unthrottled no sleep");
  check(a.presents >= 1, "frames presented");
  auto e = go(rc, 10, false, c, 25, 200);
  check(e.outcome == GENESIS_VIEWER_RUNNER_EXHAUSTED && e.dispatches == 25, "runner exhaustion disjoint from stop/yield");
  Fake w; w.closed_after = 2; Run rw;
  auto cl = go(rw, 5, false, w, 1000000, 200);
  check(cl.outcome == GENESIS_VIEWER_WINDOW_CLOSED && cl.slices == 2, "window closure stops");
  Fake af; af.use_after = 1; Run rf;
  auto ar = go(rf, 7, false, af, 1000000, 200);
  check(ar.slices > 1 && af.after_calls == (int)ar.slices, "after_slice observer runs once per completed slice (SEG-032-T009 audio drain seam)");
  Fake pf; pf.fail_present = 1; Run rp;
  check(go(rp, 100, false, pf, 1000000, 200).outcome == GENESIS_VIEWER_HOST_ERROR, "present failure is host error");
  Fake nf; Run rn; auto nn = go(rn, 4, false, nf, 1000000, 3);
  check(nn.outcome == GENESIS_VIEWER_GUEST_COMPLETE && nf.presents == 0 && nn.frames_presented == 0, "no frame -> nothing presented");
  Run rz; Fake zf; auto zr = go(rz, 0, false, zf, 10, 5);
  check(zr.outcome == GENESIS_VIEWER_INVALID_ARGUMENT, "zero slice rejected");
  GenesisRuntime nobs{}; GenesisViewerOptions o{0, 4}; auto h = host(zf); GenesisPacer p; genesis_pacer_init(&p, 0);
  check(genesis_viewer_run(&nobs, dispatch_fn, &o, &h, &p, 10).outcome == GENESIS_VIEWER_INVALID_ARGUMENT, "missing observer rejected");
}
}  // namespace

// SEG-055: presentation pacing follows the deterministic virtual frame counter, never frame-artifact publication.
void pacing_decoupling_tests() {
  // Reserved RS0/RS1 combination: every render fails closed, so nothing is ever published or presented.
  struct Rejecting { static void setup_rejecting(GenesisRuntime &r) { setup(r); r.devices.vdp.registers[12] = 0x80; } };
  for (int unthrottled = 0; unthrottled < 2; ++unthrottled) {
    Fake f; Run run;
    std::memset(&run.r, 0, sizeof(run.r)); Rejecting::setup_rejecting(run.r); attach(run.s, run.r);
    g_count = 0; g_limit = 4000;
    GenesisViewerOptions o{(uint8_t)unthrottled, 50}; auto h = host(f); GenesisPacer p; genesis_pacer_init(&p, (int)unthrottled);
    auto res = genesis_viewer_run(&run.r, dispatch_fn, &o, &h, &p, 1000000);
    check(res.outcome == GENESIS_VIEWER_GUEST_COMPLETE, "rejecting-mode run completes");
    check(run.s.o.sequence == 0 && f.presents == 0 && res.frames_presented == 0, "a rejected display mode publishes and presents nothing");
    check(run.r.virtual_frame_count >= 4, "virtual frames still elapse while every render is rejected");
    check(res.frames_paced == run.r.virtual_frame_count, "every virtual frame boundary is paced even though nothing was rendered");
    if (!unthrottled) {
      check(f.sleeps.size() + 1u >= res.frames_paced - 1u && f.sleeps.size() >= 2u,
            "throttled: a rejected frame does not let the guest run ahead of real time (one sleep per period)");
    } else {
      check(f.sleeps.empty(), "the explicit unthrottled option still never sleeps");
    }
  }
  // Guest virtual time is independent of host timing: unthrottled vs throttled vs different slicing end in identical guest state.
  Fake a, b; Run ra, rb;
  (void)go(ra, 13, false, a, 1000000, 6000);
  (void)go(rb, 977, true, b, 1000000, 6000);
  ra.r.live_frame_observer = nullptr; rb.r.live_frame_observer = nullptr;
  check(std::memcmp(&ra.r, &rb.r, sizeof(ra.r)) == 0, "guest virtual time and state do not depend on host pacing or slicing");
  check(ra.r.virtual_frame_count == rb.r.virtual_frame_count && ra.r.scheduler.master_ticks == rb.r.scheduler.master_ticks,
        "virtual frame counter and master ticks are host-timing independent");
}

// SEG-153-T056: frame-aligned host input. A project-authored guest reads both controller data ports (TH = 1, as a game's pad routine does) on every dispatch and
// records what it saw together with the guest frame; the host is the viewer driven by a frame-keyed pad script (the value is chosen from the frame number the host
// sees when it polls, like SEGARECOMP_VIEWER_PAD_SCRIPT). The complete per-dispatch trace must be the same for every viewer slice size, shorter and longer than a guest
// frame (140 dispatches here), and with or without a host component that ends slices elsewhere (a scheduled mod host's frame hooks). Before the correction the viewer
// applied each sample when its slice ended, inside a guest frame: the press reached the guest at a slice-dependent instruction (and, with slices longer than a frame,
// in a slice-dependent frame).
namespace {
struct Read { uint64_t frame; uint8_t port1, port2; };
struct Trace { GenesisRuntime *rt = nullptr; std::vector<Read> reads; bool perturb = false; uint32_t count = 0, limit = 0; int script = 0; };
Trace *g_tr = nullptr;
uint8_t data_port(GenesisRuntime *r, uint32_t address) {
  uint32_t value = 0U; GenesisRuntimeStop stop{};
  if (genesis_route_access(r, address, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop) != GENESIS_ACCESS_OK) return 0xEEU;
  return (uint8_t)value;
}
void port_write(GenesisRuntime *r, uint32_t address, uint32_t v) { GenesisRuntimeStop stop{}; (void)genesis_route_access(r, address, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, &v, &stop); }
GenesisControlTransfer reading_dispatch(GenesisRuntime *r) {
  if (g_tr->count++ >= g_tr->limit) { GenesisControlTransfer t{}; t.kind = GENESIS_COMPLETE; return t; }
  g_tr->reads.push_back({r->virtual_frame_count, data_port(r, 0xA10003u), data_port(r, 0xA10005u)});
  if (g_tr->perturb && g_tr->count % 37U == 0U) r->host_yield_request = 1U;   // another host component ending slices mid-frame
  return genesis_runtime_retire_m68k_instruction(r, 6400u, r->pc + 2u);
}
// The pad script as the host sees it when it polls (the frame number published so far).
uint8_t script_pad(int script, uint64_t frame, int port) {
  if (script == 1) {   // press and release on both ports, at different frames
    if (port == 1) return frame >= 3 && frame < 6 ? (uint8_t)(GENESIS_PAD_C | GENESIS_PAD_LEFT) : (frame >= 8 && frame < 9 ? (uint8_t)GENESIS_PAD_RIGHT : 0U);
    return frame >= 4 && frame < 7 ? (uint8_t)GENESIS_PAD_B : 0U;
  }
  if (script == 2) return port == 1 ? (uint8_t)GENESIS_PAD_C : (uint8_t)GENESIS_PAD_UP;   // held from power-on
  return 0U;
}
uint16_t host_pad1(void *) { return script_pad(g_tr->script, g_tr->rt->virtual_frame_count, 1); }
uint16_t host_pad2(void *) { return script_pad(g_tr->script, g_tr->rt->virtual_frame_count, 2); }
void noop_hook(void *, GenesisRuntime *) {}
std::vector<Read> trace_run(uint32_t slice, int script, bool mod_host, bool perturb) {
  Run run; Trace t; GenesisFrameHooks hooks{};
  std::memset(&run.r, 0, sizeof(run.r)); setup(run.r); attach(run.s, run.r);
  port_write(&run.r, 0xA10009u, 0x40u); port_write(&run.r, 0xA1000Bu, 0x40u);   // TH as outputs
  port_write(&run.r, 0xA10003u, 0x40u); port_write(&run.r, 0xA10005u, 0x40u);   // TH = 1: ?1CBRLDU
  t.rt = &run.r; t.limit = 1600; t.script = script; t.perturb = perturb; g_tr = &t;
  if (mod_host) { hooks.start = noop_hook; hooks.frame_end = noop_hook; hooks.after_snapshot = noop_hook; run.r.frame_hooks = &hooks; }
  Fake f; GenesisViewerOptions o{1, slice}; GenesisViewerHost h = host(f); h.pad1 = host_pad1; h.pad2 = host_pad2; GenesisPacer p; genesis_pacer_init(&p, 1);
  const GenesisViewerResult res = genesis_viewer_run(&run.r, reading_dispatch, &o, &h, &p, 1000000);
  check(res.outcome == GENESIS_VIEWER_GUEST_COMPLETE, "the traced run completes");
  g_tr = nullptr; run.r.frame_hooks = nullptr;
  return t.reads;
}
bool same(const std::vector<Read> &a, const std::vector<Read> &b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) if (a[i].frame != b[i].frame || a[i].port1 != b[i].port1 || a[i].port2 != b[i].port2) return false;
  return true;
}
}  // namespace

void frame_aligned_input_tests() {
  // TH = 1 reads of the masks used above (active low, bit 6 = TH)
  const uint8_t released = 0x7Fu, p1_right = 0x77u, p2_b = 0x6Fu;
  const std::vector<Read> ref = trace_run(3, 1, false, false);
  check(ref.size() == 1600 && ref.back().frame >= 10, "the reference run reads the pads across at least ten guest frames");
  for (const uint32_t slice : {3U, 50U, 139U, 977U, 5000U})
    for (const bool mod_host : {false, true})
      for (const bool perturb : {false, true})
        check(same(trace_run(slice, 1, mod_host, perturb), ref),
              ("every pad read, at every guest instruction, is the same at slice " + std::to_string(slice) + (mod_host ? " with" : " without") + " frame hooks" + (perturb ? ", slices also ended mid-frame" : "")).c_str());
  // The pad never changes inside a guest frame, on either port.
  bool constant = true;
  for (size_t i = 1; i < ref.size(); ++i) if (ref[i].frame == ref[i - 1].frame && (ref[i].port1 != ref[i - 1].port1 || ref[i].port2 != ref[i - 1].port2)) constant = false;
  check(constant, "the pad the guest reads never changes inside a frame (both ports)");
  // Bounded latency: a change the host sees during frame F (its poll at the start of F) is visible from the first instruction of frame F + 1, never later, on both ports.
  {
    uint64_t press = UINT64_MAX, release = UINT64_MAX, right = UINT64_MAX, p2_press = UINT64_MAX, p2_release = UINT64_MAX;
    for (const Read &r : ref) {
      if (press == UINT64_MAX && r.port1 != released) press = r.frame;
      if (press != UINT64_MAX && release == UINT64_MAX && r.frame > press && r.port1 == released) release = r.frame;
      if (right == UINT64_MAX && r.port1 == p1_right) right = r.frame;
      if (p2_press == UINT64_MAX && r.port2 == p2_b) p2_press = r.frame;
      if (p2_press != UINT64_MAX && p2_release == UINT64_MAX && r.frame > p2_press && r.port2 == released) p2_release = r.frame;
    }
    check(press == 4 && release == 7, "port 1: a press scripted for frames 3..5 is seen in frames 4..6 (one frame, at the boundary)");
    check(right == 9, "port 1: a one-frame press (frame 8) is seen for exactly frame 9");
    check(p2_press == 5 && p2_release == 8, "port 2: a press scripted for frames 4..6 is seen in frames 5..7, independently of port 1");
    uint64_t right_frames = 0; for (const Read &r : ref) if (r.port1 == p1_right && r.frame != right) right_frames = 1;
    check(right_frames == 0, "the one-frame press is never seen outside its frame");
  }
  // Frame zero: input the host holds at power-on is what the guest reads from its very first instruction (power-on is frame 0's boundary), for every slicing.
  for (const uint32_t slice : {3U, 977U}) {
    const std::vector<Read> z = trace_run(slice, 2, true, false);
    check(!z.empty() && z.front().frame == 0 && z.front().port1 == 0x5Fu && z.front().port2 == 0x7Eu, "frame 0 reads the pads held at power-on on both ports");
  }
  // Staging semantics.
  GenesisRuntime r{};
  genesis_runtime_stage_pad1(&r, GENESIS_PAD_A); genesis_runtime_stage_pad2(&r, GENESIS_PAD_B);
  check(r.pad1 == GENESIS_PAD_A && r.pad2 == GENESIS_PAD_B, "before the guest has run, a staged sample is committed at once (frame 0)");
  r.scheduler.master_ticks = 100U;
  genesis_runtime_stage_pad1(&r, GENESIS_PAD_C);
  check(r.pad1 == GENESIS_PAD_A && r.pad1_staged == GENESIS_PAD_C, "once the guest runs, a staged sample waits for the next frame onset");
  genesis_runtime_stage_pad1(&r, GENESIS_PAD_UP);
  check(r.pad1_staged == GENESIS_PAD_UP, "the latest sample before the onset is the one committed (no stale sample is queued)");
  genesis_runtime_set_pad1(&r, GENESIS_PAD_B);
  check(r.pad1 == GENESIS_PAD_B && (r.pad_staged & 1U) == 0U && (r.pad_staged & 2U) != 0U, "a direct set is immediate and ends staging for that port only");
  genesis_runtime_stage_pad1(nullptr, 1); genesis_runtime_stage_pad2(nullptr, 1);   // null-safe
}

int main() { pacer_tests(); options_tests(); pad_tests(); run_tests(); pacing_decoupling_tests(); frame_aligned_input_tests(); restore_tests(); return failures ? 1 : 0; }
