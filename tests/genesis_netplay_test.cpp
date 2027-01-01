// ADR 0427: the Genesis adapter of online play (genesis_netplay.h) with two whole machines in one process, over loopback UDP that this test delays, loses and reorders. Project-authored synthetic machine only (no ROM).
#include "genesis_netplay.h"
#include "mod_scheduler.h"
#include "runtime.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool value, const char *message) {
  if (!value) { std::printf("FAIL: %s\n", message); ++failures; }
}
void set_env(const char *name, const char *value) {
#ifdef _WIN32
  _putenv_s(name, value != nullptr ? value : "");
#else
  if (value != nullptr) setenv(name, value, 1); else unsetenv(name);
#endif
}

// The guest reads both controllers through the real I/O route and folds them into its registers and work RAM: a wrong button in any frame changes everything after it.
GenesisControlTransfer program(GenesisRuntime *rt) {
  GenesisRuntimeStop stop{};
  std::uint32_t value = 0;
  if (rt->d[7] == 0U) {
    for (const std::uint32_t port : {0xA10009U, 0xA10003U, 0xA1000BU, 0xA10005U}) {
      value = 0x40U;
      (void)genesis_route_access(rt, port, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, &value, &stop);
    }
    rt->d[7] = 1U;
  }
  for (const std::uint32_t port : {0xA10003U, 0xA10005U})   // a six-button pad's whole sequence (ADR 0426): X, Y, Z and Mode come after the third fall
    for (int i = 0; i < 4; ++i)
      for (const std::uint32_t th : {0x00U, 0x40U}) {
        value = th;
        (void)genesis_route_access(rt, port, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, &value, &stop);
        value = 0;
        (void)genesis_route_access(rt, port, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop);
        rt->d[3] = rt->d[3] * 41U + value;
      }
  value = 0;
  (void)genesis_route_access(rt, 0xA10003U, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop);
  rt->d[1] = rt->d[1] * 31U + value;
  value = 0;
  (void)genesis_route_access(rt, 0xA10005U, GENESIS_ACCESS_BYTE, GENESIS_ACCESS_READ, &value, &stop);
  rt->d[2] = rt->d[2] * 37U + value;
  rt->work_ram[rt->d[0] % 2048U] ^= static_cast<std::uint8_t>(rt->d[1] + rt->d[2]);
  rt->d[0] += 1U;
  return genesis_runtime_retire_m68k_instruction(rt, 640U, rt->pc);
}

// A mod with a state of its own that changes the guest and what the guest sees: it counts frames and presses player 2's buttons into memory.
struct ModState { std::uint32_t frames = 0, sum = 0; };
void phase(void *state, const SegaModHost *h) {
  auto *m = static_cast<ModState *>(state);
  if (h->phase != SEGA_MOD_PHASE_INPUT) return;
  std::uint32_t v = 0;
  ++m->frames;
  h->input_get(2, &v);
  m->sum = m->sum * 33U + v + m->frames;
  if (genesis_mod_processor((m->sum & 0x40U) != 0U ? 140U : 100U) != SEGA_MOD_OK) std::abort();   // ADR 0429: changes from frame to frame, so a rollback has to bring it back
  h->input_get(1, &v);
  h->input_set(1, v ^ (m->sum & 0x10U));
}
int save_state(void *state, std::uint8_t *out, std::uint32_t capacity, std::uint32_t *length) {
  if (capacity < sizeof(ModState)) return -1;
  std::memcpy(out, state, sizeof(ModState));
  *length = sizeof(ModState);
  return 0;
}
int load_state(void *state, const std::uint8_t *data, std::uint32_t length) {
  if (length != sizeof(ModState)) return -1;
  std::memcpy(state, data, sizeof(ModState));
  return 0;
}

int produce(const std::uint8_t *, const std::uint8_t *, const std::uint8_t *, const std::uint16_t *, GenesisFrameArtifact *) { return -1; }

// The line: each side's own socket link behind a queue.
std::uint64_t g_clock = 1000;
std::uint32_t g_random = 7;
std::uint32_t next() { g_random = g_random * 1103515245U + 12345U; return g_random >> 16; }
struct Line {
  SvNetplayLink inner{};
  struct Late { std::uint64_t due; std::vector<std::uint8_t> data; };
  std::deque<Late> out;
  unsigned delay = 0, jitter = 0, loss = 0;
  static void send(void *c, const std::uint8_t *data, std::size_t size, int to_sender) {
    auto *l = static_cast<Line *>(c);
    if (to_sender != 0 || l->delay == 0U) { l->inner.send(l->inner.ctx, data, size, to_sender); return; }
    if (next() % 100U < l->loss) return;
    l->out.push_back({g_clock + l->delay + (l->jitter != 0U ? next() % l->jitter : 0U), std::vector<std::uint8_t>(data, data + size)});
  }
  static std::size_t receive(void *c, std::uint8_t *data, std::size_t cap, int *from) { auto *l = static_cast<Line *>(c); return l->inner.receive(l->inner.ctx, data, cap, from); }
  static void keep(void *c, int k) { auto *l = static_cast<Line *>(c); l->inner.keep_sender(l->inner.ctx, k); }
  static std::uint64_t now(void *) { return g_clock; }
  static int random(void *c, std::uint8_t *o, std::size_t n) { auto *l = static_cast<Line *>(c); return l->inner.random(l->inner.ctx, o, n); }
  void deliver() {
    for (std::size_t i = 0; i < out.size();) {
      if (out[i].due > g_clock) { ++i; continue; }
      inner.send(inner.ctx, out[i].data.data(), out[i].data.size(), 0);
      out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
    }
  }
  void wrap(SvNetplay &np) {
    inner = np.link;
    np.phase_since = np.last_heard = np.last_sent = g_clock;   // the session has read the real clock already
    np.link.ctx = this; np.link.send = send; np.link.receive = receive; np.link.keep_sender = keep; np.link.now_ms = now; np.link.random = random;
  }
};

struct Machine {
  std::unique_ptr<GenesisRuntime> rt = std::make_unique<GenesisRuntime>();
  std::unique_ptr<GenesisModScheduler> sched = std::make_unique<GenesisModScheduler>();
  std::unique_ptr<GenesisFrameArtifact> latest = std::make_unique<GenesisFrameArtifact>();
  SegaModProvider provider{};
  ModState mod_state;
  GenesisSnapshotModState snapshot{};
  GenesisSnapshotMachine parts{};
  GenesisSnapshotIdentity identity{};
  GenesisLiveFrameObserver observer{};
  GenesisNetplay net{};
  Line line;
  bool mod;
  std::string error;
  explicit Machine(bool with_mod, bool with_state = true) : mod(with_mod) {
    std::memset(static_cast<void *>(rt.get()), 0, sizeof *rt);
    rt->pc = 0x200U;
    rt->sr = 0x2700U;
    std::uint16_t *regs = rt->devices.vdp.registers;
    regs[1] = 0x44; regs[2] = 0x30; regs[4] = 0x04; regs[5] = 0x28; regs[11] = 0x04; regs[12] = 0x81; regs[16] = 0x01;
    observer.producer = produce;
    observer.latest = latest.get();
    parts.runtime = rt.get();
    if (!mod) return;
    provider.size = sizeof provider;
    provider.abi_major = SEGA_MOD_ABI_MAJOR;
    provider.platform = SEGA_MOD_PLATFORM_GENESIS;
    provider.name = "together";
    provider.implementation_version = 1;
    provider.phase = phase;
    provider.save_state = save_state;
    provider.load_state = load_state;
    GenesisModConfig c{};
    c.mod_id = "together";
    c.provider = &provider;
    c.provider_state = &mod_state;
    c.required[0] = (UINT64_C(1) << SEGA_MOD_CAP_INPUT_READ) | (UINT64_C(1) << SEGA_MOD_CAP_INPUT_INTERCEPT) | (UINT64_C(1) << SEGA_MOD_CAP_RENDER_PLAYERS) | (with_state ? UINT64_C(1) << SEGA_MOD_CAP_STATE_MOD : 0U);
    c.state_schema = with_state ? 1U : 0U;
    c.phase_mask = 1U << SEGA_MOD_PHASE_INPUT;
    const char *why = "";
    check(genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) == 0, why);
    genesis_mod_snapshot_state(sched.get(), &snapshot);
    parts.mod = &snapshot;
  }
  ~Machine() { genesis_netplay_close(&net); if (mod) genesis_mod_scheduler_detach(sched.get()); }
  int open(const char *host, const char *join, const char *delay = nullptr) {
    char text[240] = "";
    set_env("SEGARECOMP_NET_HOST", host); set_env("SEGARECOMP_NET_JOIN", join); set_env("SEGARECOMP_NET_DELAY", delay); set_env("SEGARECOMP_NET_CODE", "together");
    const int rc = genesis_netplay_open(&net, &parts, &identity, program, &observer, nullptr, text, sizeof text);
    error = text;
    if (rc == 1) { net.allowance = UINT64_MAX; line.wrap(net.np); }
    return rc;
  }
  std::vector<std::uint8_t> state() {
    std::uint8_t *data = nullptr;
    std::uint32_t size = 0;
    check(genesis_netplay_save(&net, &data, &size) == 0, "the machine can be saved");
    std::vector<std::uint8_t> copy(data, data + size);
    genesis_netplay_release(&net, data);
    return copy;
  }
};

void two_machines(bool with_mod, unsigned delay, unsigned jitter, unsigned loss, bool six = false) {
  Machine host(with_mod), guest(with_mod);
  std::string address;
  int rc = -1;
  for (unsigned port = 42411U; port < 42440U && rc != 1; ++port) { rc = host.open(std::to_string(port).c_str(), nullptr, "1"); address = "127.0.0.1:" + std::to_string(port); }
  check(rc == 1, "a game is hosted");
  if (rc != 1) { std::printf("%s\n", host.error.c_str()); return; }
  host.line.delay = guest.line.delay = delay; host.line.jitter = guest.line.jitter = jitter; host.line.loss = guest.line.loss = loss;
  if (six) {   // ADR 0426: each player has chosen other pads; the host's are played with
    check(genesis_runtime_set_pad_type(host.rt.get(), 0U, GENESIS_PAD_SIX_BUTTON) == 0 && genesis_runtime_set_pad_type(host.rt.get(), 1U, GENESIS_PAD_SIX_BUTTON) == 0, "the host has six-button pads");
    check(genesis_runtime_set_pad_type(guest.rt.get(), 0U, GENESIS_PAD_SIX_BUTTON) == 0, "the other computer has one of each");
  }
  const std::uint16_t alone[2] = {GENESIS_PAD_UP, 0};
  for (int i = 0; i < 40; ++i) check(genesis_netplay_run_frame(&host.net, alone, 0U) == 0, "the host plays alone at first");
  check(guest.open(nullptr, address.c_str()) == 1, "it is joined");
  for (int i = 0; i < 9; ++i) check(genesis_netplay_run_frame(&guest.net, alone, 0U) == 0, "the other machine has another past");
  std::uint64_t due[2] = {0, 0};
  std::uint16_t pad[2] = {0, 0};
  Machine *side[2] = {&host, &guest};
  for (int ms = 0; ms < 20000 && host.net.np.stats.frames < 600U; ++ms) {
    ++g_clock;
    for (int i = 0; i < 2; ++i) {
      side[i]->line.deliver();
      sv_netplay_poll(&side[i]->net.np);
      if (side[i]->net.np.phase != SV_NETPLAY_RUNNING || g_clock * 1000U < due[i]) continue;
      if (next() % 6U == 0U) pad[i] = static_cast<std::uint16_t>(next() & 0xFFFU);
      if (sv_netplay_step(&side[i]->net.np, pad[i]) == SV_NETPLAY_STEP_NEW) due[i] = (due[i] + 50000U < g_clock * 1000U ? g_clock * 1000U : due[i]) + 16683U + static_cast<std::uint64_t>(16683U) * sv_netplay_hold_back(&side[i]->net.np) / 1000000U;
    }
  }
  const SvNetplayStats &a = host.net.np.stats, &b = guest.net.np.stats;
  if (a.frames < 300U) std::printf("host: phase %d, %s; guest: phase %d, %s\n", static_cast<int>(host.net.np.phase), sv_netplay_end_text(host.net.np.last_end), static_cast<int>(guest.net.np.phase), sv_netplay_end_text(guest.net.np.last_end));
  check(a.frames >= 300U && a.checks >= 3U && b.checks >= 3U, "hundreds of frames are played and compared");
  check(a.rollbacks > 5U && b.rollbacks > 5U, "wrong guesses are corrected on both sides");
  // Both run to the same frame with every button known: the machines are the same byte for byte.
  const std::uint64_t goal = (host.rt->virtual_frame_count > guest.rt->virtual_frame_count ? host.rt->virtual_frame_count : guest.rt->virtual_frame_count) + 12U;
  for (int ms = 0; ms < 6000; ++ms) {
    ++g_clock;
    for (Machine *m : side) {
      m->line.deliver();
      sv_netplay_poll(&m->net.np);
      if (m->net.np.phase == SV_NETPLAY_RUNNING && m->rt->virtual_frame_count < goal) (void)sv_netplay_step(&m->net.np, 0U);   // hands off: the last frames are guessed right
    }
    if (host.rt->virtual_frame_count == goal && guest.rt->virtual_frame_count == goal && host.net.np.remote_have >= goal && guest.net.np.remote_have >= goal) break;
  }
  check(host.rt->virtual_frame_count == goal && guest.rt->virtual_frame_count == goal, "both reach the same frame");
  check(guest.rt->pad_type[0] == host.rt->pad_type[0] && guest.rt->pad_type[1] == host.rt->pad_type[1] && host.rt->pad_type[1] == (six ? GENESIS_PAD_SIX_BUTTON : GENESIS_PAD_THREE_BUTTON), "both have the host's pads");
  check(host.state() == guest.state(), "the two machines are equal, mod included");
  check(host.rt->live_frame_observer == guest.rt->live_frame_observer || host.rt->live_frame_observer == &host.observer, "the observer is back after frames that were run again");
  if (with_mod) check(host.mod_state.frames == guest.mod_state.frames && host.mod_state.sum == guest.mod_state.sum && host.mod_state.frames > 300U, "the mod's own state went along, and was never counted twice");
  std::printf("%s, %u ms +%u, %u%% lost: %llu frames, %llu rollbacks here and %llu there (deepest %u)\n", with_mod ? "with a mod" : "plain", delay, jitter, loss, static_cast<unsigned long long>(a.frames), static_cast<unsigned long long>(a.rollbacks), static_cast<unsigned long long>(b.rollbacks), static_cast<unsigned>(a.deepest));
  set_env("SEGARECOMP_NET_HOST", nullptr); set_env("SEGARECOMP_NET_JOIN", nullptr); set_env("SEGARECOMP_NET_DELAY", nullptr); set_env("SEGARECOMP_NET_CODE", nullptr);
}

// What follows a state names the pads; a wrong one from the line is refused before anything is changed.
void wrong_pads() {
  Machine m(false);
  m.net.runtime = m.rt.get(); m.net.parts = m.parts; m.net.identity = m.identity;
  const std::uint8_t wrong[3][6] = {{0, 0x10, 0, 0, 0, 0}, {0, 0, 0, 0xFF, 0, 0}, {1, 0, 1, 0, 1, 2}};
  for (const auto &pads : wrong) check(genesis_netplay_hold(&m.net, pads) != 0 && m.rt->pad1 == 0U && m.rt->pad_type[0] == GENESIS_PAD_THREE_BUTTON, "unknown buttons or pads are refused");
}

void refusals() {
  {
    Machine m(true, false);
    check(m.open("42450", nullptr) == -1 && m.error.find("state.mod") != std::string::npos, "a mod that changes the game and cannot be saved is refused, with the reason");
  }
  Machine m(false);
  check(m.open("42450", "127.0.0.1") == -1, "hosting and joining at once is refused");
  check(m.open("99999", nullptr) == -1 && m.open("abc", nullptr) == -1, "a port that is none is refused");
  check(m.open("42450", nullptr, "9") == -1 && m.open("42450", nullptr, "-1") == -1, "a delay that is none is refused");
  check(m.open(nullptr, nullptr) == 0, "nothing asked for, nothing opened");
  // Another mod set or image is another game: the identities differ.
  Machine plain(false), modded(true), other(false);
  other.identity.source_sha256[0] = 1U;
  std::uint8_t a[32], b[32], c[32], d[32];
  char text[200];
  for (Machine *x : {&plain, &modded, &other, &m}) { x->net.runtime = x->rt.get(); x->net.parts = x->parts; x->net.identity = x->identity; }
  check(genesis_netplay_identity(&plain.net, a, text, sizeof text) == 0 && genesis_netplay_identity(&modded.net, b, text, sizeof text) == 0 && genesis_netplay_identity(&other.net, c, text, sizeof text) == 0 && genesis_netplay_identity(&m.net, d, text, sizeof text) == 0, "identities are made");
  check(std::memcmp(a, b, 32) != 0 && std::memcmp(a, c, 32) != 0 && std::memcmp(a, d, 32) == 0, "the same game has the same identity, another has another");
}
}  // namespace

int main() {
  refusals();
  two_machines(false, 45U, 10U, 3U);
  two_machines(true, 60U, 30U, 10U);
  two_machines(false, 50U, 20U, 5U, true);
  two_machines(true, 60U, 30U, 10U, true);
  wrong_pads();
  if (failures == 0) std::puts("genesis_netplay_test: ok");
  return failures == 0 ? 0 : 1;
}
