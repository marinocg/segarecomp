// ADR 0426: the six-button pad of the Genesis and Sega CD controller ports. Every expected byte is derived by hand from docs/references/genesis-six-button-pad.md. Synthetic machine only (no ROM).
#include "genesis_session_machine.h"
#include "genesis_snapshot.h"
#include "mod_scheduler.h"
#include "runtime.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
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
void set_env(const char *name, const char *value) {
#ifdef _WIN32
  _putenv_s(name, value != nullptr ? value : "");
#else
  if (value != nullptr) setenv(name, value, 1); else unsetenv(name);
#endif
}

constexpr uint32_t kData[2] = {0xA10003U, 0xA10005U}, kCtrl[2] = {0xA10009U, 0xA1000BU};
constexpr uint64_t kLine = 3420U;

std::unique_ptr<GenesisRuntime> machine() {
  auto rt = std::make_unique<GenesisRuntime>();
  std::memset(static_cast<void *>(rt.get()), 0, sizeof(GenesisRuntime));
  rt->pc = 0x200U;
  rt->sr = 0x2700U;
  rt->scheduler.master_ticks = 1000000U;
  return rt;
}
void write(GenesisRuntime &rt, uint32_t address, uint32_t value, GenesisAccessWidth width = GENESIS_ACCESS_BYTE) {
  GenesisRuntimeStop stop{};
  check(genesis_route_access(&rt, address, width, GENESIS_ACCESS_WRITE, &value, &stop) == GENESIS_ACCESS_OK, "controller write");
}
uint32_t read(GenesisRuntime &rt, uint32_t address, GenesisAccessWidth width = GENESIS_ACCESS_BYTE) {
  GenesisRuntimeStop stop{};
  uint32_t value = 0xDEADU;
  check(genesis_route_access(&rt, address, width, GENESIS_ACCESS_READ, &value, &stop) == GENESIS_ACCESS_OK, "controller read");
  return value;
}
// Both TH levels of one poll, eight reads: high low high low high low high low.
std::vector<uint32_t> poll(GenesisRuntime &rt, unsigned port, unsigned reads = 8U) {
  std::vector<uint32_t> out;
  for (unsigned i = 0; i < reads; ++i) {
    write(rt, kData[port], (i & 1U) == 0U ? 0x40U : 0x00U);
    out.push_back(read(rt, kData[port]));
  }
  return out;
}
std::unique_ptr<GenesisRuntime> six(unsigned port = 0U) {
  auto rt = machine();
  check(genesis_runtime_set_pad_type(rt.get(), port, GENESIS_PAD_SIX_BUTTON) == 0, "plug in a six-button pad");
  write(*rt, kData[port], 0x40U);   // the latch first: making TH an output with a low latch would be a fall
  write(*rt, kCtrl[port], 0x40U);
  return rt;
}
void expect(const std::vector<uint32_t> &got, const std::vector<uint32_t> &want, const std::string &what) {
  if (got == want) return;
  ++failures;
  std::printf("FAIL: %s\n  got ", what.c_str());
  for (const auto v : got) std::printf(" %02X", v);
  std::printf("\n  want");
  for (const auto v : want) std::printf(" %02X", v);
  std::printf("\n");
}

void protocol() {
  // high 1CBRLDU, low 0SA00DU, third low 0SA0000, the high after it 1CBMXYZ, fourth low 0SA1111
  for (unsigned port = 0; port < 2U; ++port) {
    auto rt = six(port);
    const auto set = [&](uint16_t mask) { if (port == 0U) genesis_runtime_set_pad1(rt.get(), mask); else genesis_runtime_set_pad2(rt.get(), mask); };
    const std::string at = "port " + std::to_string(port + 1U) + ": ";
    expect(poll(*rt, port), {0x7F, 0x33, 0x7F, 0x33, 0x7F, 0x30, 0x7F, 0x3F}, at + "nothing held");
    expect(poll(*rt, port, 4U), {0x7F, 0x3F, 0x7F, 0x3F}, at + "until the time-out the low lines stay high");
    const struct { uint16_t mask; uint32_t high; const char *name; } extra[] = {
        {GENESIS_PAD_Z, 0x7EU, "Z"}, {GENESIS_PAD_Y, 0x7DU, "Y"}, {GENESIS_PAD_X, 0x7BU, "X"}, {GENESIS_PAD_MODE, 0x77U, "Mode"}, {GENESIS_PAD_EXTRA_MASK, 0x70U, "all four"}};
    for (const auto &e : extra) {
      rt->scheduler.master_ticks += GENESIS_SIX_BUTTON_TIMEOUT_TICKS;
      set(e.mask);
      expect(poll(*rt, port), {0x7F, 0x33, 0x7F, 0x33, 0x7F, 0x30, e.high, 0x3F}, at + e.name + " appears only in the high after the third low");
    }
    // The eight old buttons keep their places, and the directions are hidden where the pad reports something else.
    rt->scheduler.master_ticks += GENESIS_SIX_BUTTON_TIMEOUT_TICKS;
    set(GENESIS_PAD_THREE_BUTTON_MASK);
    expect(poll(*rt, port), {0x40, 0x00, 0x40, 0x00, 0x40, 0x00, 0x4F, 0x0F}, at + "the three-button buttons through the whole sequence");
  }
}

void timeout() {
  auto rt = six();
  genesis_runtime_set_pad1(rt.get(), GENESIS_PAD_X | GENESIS_PAD_UP);
  poll(*rt, 0, 6U);   // the third low
  rt->scheduler.master_ticks += GENESIS_SIX_BUTTON_TIMEOUT_TICKS - 1U;
  write(*rt, kData[0], 0x40U);
  check(read(*rt, kData[0]) == 0x7BU, "one tick before the time-out the count still holds: X");
  rt->scheduler.master_ticks += 1U;
  check(read(*rt, kData[0]) == 0x7EU, "at the time-out the pad answers from the start again: Up");
  expect(poll(*rt, 0), {0x7E, 0x32, 0x7E, 0x32, 0x7E, 0x30, 0x7B, 0x3F}, "and the next poll counts from the start");
  // every fall restarts the time-out: falls 25 lines apart are one sequence, a game that reads once a frame (262 lines) never sees the extra groups
  rt->scheduler.master_ticks += GENESIS_SIX_BUTTON_TIMEOUT_TICKS;
  uint32_t last = 0;
  for (int i = 0; i < 3; ++i) { write(*rt, kData[0], 0x40U); write(*rt, kData[0], 0x00U); last = read(*rt, kData[0]); rt->scheduler.master_ticks += 25U * kLine; }
  check(last == 0x30U, "three falls 25 lines apart reach the third low");
  rt->scheduler.master_ticks += GENESIS_SIX_BUTTON_TIMEOUT_TICKS;
  for (int i = 0; i < 6; ++i) { expect(poll(*rt, 0, 2U), {0x7E, 0x32}, "a once-a-frame three-button poll"); rt->scheduler.master_ticks += 262U * kLine; }
}

void lines() {
  // TH as an input is pulled high: making it an output whose latch is low is a fall too.
  auto rt = six();
  genesis_runtime_set_pad1(rt.get(), GENESIS_PAD_MODE);
  write(*rt, kCtrl[0], 0x00U);
  write(*rt, kData[0], 0x00U);
  for (int i = 0; i < 3; ++i) { write(*rt, kCtrl[0], 0x40U); write(*rt, kCtrl[0], 0x00U); }
  check((read(*rt, kData[0]) & 0x3FU) == 0x37U, "falls made with the direction register count");
  // a write that keeps TH low, and a word write, are not extra falls
  rt = six();
  for (int i = 0; i < 2; ++i) { write(*rt, kData[0], 0x40U); write(*rt, kData[0], 0x00U); write(*rt, kData[0], 0x00U); }
  check(read(*rt, kData[0]) == 0x33U, "writing low twice is one fall");
  rt = six();
  for (int i = 0; i < 3; ++i) { write(*rt, kData[0] - 1U, 0x40U, GENESIS_ACCESS_WORD); write(*rt, kData[0] - 1U, 0x00U, GENESIS_ACCESS_WORD); }
  check((read(*rt, kData[0] - 1U, GENESIS_ACCESS_WORD) & 0xFFU) == 0x30U, "word accesses drive the same pad");
  // the ports are independent, and a three-button pad never counts
  rt = six();
  write(*rt, kCtrl[1], 0x40U);
  genesis_runtime_set_pad2(rt.get(), GENESIS_PAD_ALL_MASK & static_cast<uint16_t>(~GENESIS_PAD_THREE_BUTTON_MASK));
  expect(poll(*rt, 1), {0x7F, 0x33, 0x7F, 0x33, 0x7F, 0x33, 0x7F, 0x33}, "a three-button pad answers two groups for ever, whatever the host holds");
  check(rt->devices.controller_io.th_falls[0] == 0U && rt->devices.controller_io.th_falls[1] == 0U && rt->devices.controller_io.th_fall_tick[1] == 0U, "and keeps no state");
}

void choices() {
  auto rt = machine();
  check(rt->pad_type[0] == GENESIS_PAD_THREE_BUTTON && rt->pad_type[1] == GENESIS_PAD_THREE_BUTTON, "a zeroed machine has three-button pads");
  check(genesis_runtime_set_pad_type(rt.get(), 2U, GENESIS_PAD_SIX_BUTTON) != 0 && genesis_runtime_set_pad_type(nullptr, 0U, GENESIS_PAD_SIX_BUTTON) != 0, "a port or machine that does not exist");
  rt = six();
  poll(*rt, 0, 6U);
  check(genesis_runtime_set_pad_type(rt.get(), 0U, GENESIS_PAD_THREE_BUTTON) == 0 && rt->devices.controller_io.th_falls[0] == 0U, "changing the pad clears its counter");
  rt->pad_type_locked = 1U;
  check(genesis_runtime_set_pad_type(rt.get(), 0U, GENESIS_PAD_THREE_BUTTON) == 0 && genesis_runtime_set_pad_type(rt.get(), 0U, GENESIS_PAD_SIX_BUTTON) != 0, "a locked machine keeps its pads");

  const auto field = [](const char *text) { uint8_t f[17]; std::snprintf(reinterpret_cast<char *>(f), sizeof f, "%-16s", text); return genesis_pad_type_from_support_field(f); };
  check(field("J6") == GENESIS_PAD_SIX_BUTTON && field("J               ") == GENESIS_PAD_THREE_BUTTON && field("") == GENESIS_PAD_THREE_BUTTON && field("JKM6") == GENESIS_PAD_SIX_BUTTON, "the header's device letters");
  check(genesis_pad_type_from_support_field(nullptr) == GENESIS_PAD_THREE_BUTTON && genesis_runtime_game_pad_type(nullptr) == GENESIS_PAD_THREE_BUTTON, "no header: three buttons");

  GenesisPadChoice c[2];
  check(genesis_pad_choice_parse("6", c) == 0 && c[0] == GENESIS_PAD_CHOICE_SIX && c[1] == GENESIS_PAD_CHOICE_SIX, "one value is both ports");
  check(genesis_pad_choice_parse("auto,3", c) == 0 && c[0] == GENESIS_PAD_CHOICE_AUTO && c[1] == GENESIS_PAD_CHOICE_THREE, "two values");
  for (const char *bad : {"", "4", "6,", ",6", "6,3,3", "6 3", "AUTO", "66"}) check(genesis_pad_choice_parse(bad, c) != 0 && c[0] == GENESIS_PAD_CHOICE_AUTO && c[1] == GENESIS_PAD_CHOICE_THREE, std::string("refused and left alone: '") + bad + "'");
}

std::vector<uint8_t> capture(GenesisRuntime &rt) {
  GenesisSnapshotMachine m{};
  m.runtime = &rt;
  GenesisSnapshotIdentity id{};
  std::vector<uint8_t> out;
  GenesisSnapshotBuffer b{};
  check(genesis_snapshot_capture(&m, &id, nullptr, &b) == GENESIS_SNAPSHOT_OK, "capture");
  if (b.data != nullptr) { out.assign(b.data, b.data + b.size); genesis_snapshot_buffer_free(&b); }
  return out;
}
void snapshots() {
  const auto restore = [](GenesisRuntime &rt, const std::vector<uint8_t> &s) {
    GenesisSnapshotMachine m{};
    m.runtime = &rt;
    GenesisSnapshotIdentity id{};
    return genesis_snapshot_restore(&m, &id, s.data(), s.size());
  };
  auto rt = six();
  const auto idle = capture(*rt);
  genesis_runtime_set_pad1(rt.get(), GENESIS_PAD_Y);
  poll(*rt, 0, 6U);
  const auto mid = capture(*rt);
  check(mid.size() == idle.size() + 18U, "only a counting pad adds bytes to a save state");
  auto other = six();
  check(restore(*other, mid) == GENESIS_SNAPSHOT_OK, "restore in the middle of a poll");
  genesis_runtime_set_pad1(other.get(), GENESIS_PAD_Y);
  write(*other, kData[0], 0x40U);
  check(read(*other, kData[0]) == 0x7DU, "the restored pad continues the poll where it was: Y");
  check(restore(*other, idle) == GENESIS_SNAPSHOT_OK && other->devices.controller_io.th_falls[0] == 0U, "a state without the count clears it");
  auto three = machine();
  check(restore(*three, mid) == GENESIS_SNAPSHOT_OK, "the same state with a three-button pad plugged in");
  write(*three, kData[0], 0x40U);
  check(read(*three, kData[0]) == 0x7FU, "answers as a three-button pad");
}

void intercept(void *, const SegaModHost *h) {
  uint32_t v = 0;
  if (h->phase == SEGA_MOD_PHASE_INPUT) { h->input_get(1, &v); check(v <= 0xFFU, "the mod interface keeps its eight buttons"); h->input_set(1, v | GENESIS_PAD_UP); }
}
GenesisControlTransfer program(GenesisRuntime *rt) {   // polls both groups and the extra one on every dispatch and folds what it sees
  for (const uint32_t v : poll(*rt, 0, 8U)) rt->d[1] = rt->d[1] * 31U + v;
  rt->work_ram[rt->d[0] % 2048U] ^= static_cast<uint8_t>(rt->d[1]);
  rt->d[0] += 1U;
  return genesis_runtime_retire_m68k_instruction(rt, 100000U, rt->pc);
}
void mods() {
  check(genesis_mod_pad_word(0x01U, 0xF02U) == 0xF01U, "a mod replaces the eight buttons and X, Y, Z and Mode stay the player's");
  auto rt = six();
  auto sched = std::make_unique<GenesisModScheduler>();
  SegaModProvider provider{};
  provider.size = sizeof provider;
  provider.abi_major = SEGA_MOD_ABI_MAJOR;
  provider.platform = SEGA_MOD_PLATFORM_GENESIS;
  provider.name = "intercept";
  provider.implementation_version = 1;
  provider.phase = intercept;
  GenesisModConfig c{};
  c.mod_id = "intercept";
  c.provider = &provider;
  c.required[0] = (UINT64_C(1) << SEGA_MOD_CAP_INPUT_READ) | (UINT64_C(1) << SEGA_MOD_CAP_INPUT_INTERCEPT);
  c.phase_mask = 1U << SEGA_MOD_PHASE_INPUT;
  const char *why = "";
  check(genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) == 0, "the mod attaches");
  genesis_runtime_set_pad1(rt.get(), GENESIS_PAD_X);
  (void)genesis_runtime_run(rt.get(), program, 40U);
  check(rt->virtual_frame_count > 0U && rt->mod_pad1 == (GENESIS_PAD_X | GENESIS_PAD_UP), "the guest sees the mod's Up and the player's X");
  genesis_mod_scheduler_detach(sched.get());
}

// A recording made with a six-button pad names it; the replay plugs the same pads in, whatever the host would choose, and ends on the same machine.
void sessions() {
  const char *file = "segarecomp-six-button.rec";
  char error[320];
  struct Run {
    std::unique_ptr<GenesisRuntime> rt = machine();
    GenesisSessionMachineDigest md{};
    GenesisSessionDigest digest{};
    GenesisSession session{};
    Run() { rt->scheduler.master_ticks = 0U; GenesisSnapshotMachine m{}; m.runtime = rt.get(); genesis_session_machine_digest_init(&digest, &md, &m, nullptr); write(*rt, kCtrl[0], 0x40U); }
  };
  const auto drive = [](Run &r, uint32_t slice, uint64_t stop_at, bool hold) {
    for (int guard = 0; !r.session.done && guard < 1000000; ++guard) {
      if (hold) r.rt->pad1 = static_cast<uint16_t>((r.rt->virtual_frame_count % 7U) << 8U | (r.rt->virtual_frame_count & 0xFU));
      if (r.session.mode == GENESIS_SESSION_RECORD && r.rt->virtual_frame_count >= stop_at) (void)genesis_session_request_end(&r.session);
      (void)genesis_runtime_run(r.rt.get(), program, slice);
    }
  };
  set_env("SEGARECOMP_ROM_SHA256", "1111111111111111111111111111111111111111111111111111111111111111");
  set_env("SEGARECOMP_SAVE_VARIANT", nullptr);
  set_env("SEGARECOMP_REPLAY", nullptr);
  set_env("SEGARECOMP_RECORD", file);
  Run rec;
  check(genesis_runtime_set_pad_type(rec.rt.get(), 0U, GENESIS_PAD_SIX_BUTTON) == 0, "six buttons for the recording");
  check(genesis_session_from_environment(&rec.session, rec.rt.get(), &rec.digest, error, sizeof error) == 1, "record installs");
  drive(rec, 3U, 40U, true);
  check(rec.session.done && !rec.session.failed, "recording ended");
  check(genesis_runtime_set_pad_type(rec.rt.get(), 0U, GENESIS_PAD_THREE_BUTTON) != 0, "the pad cannot be changed during the session");
  genesis_session_finish(&rec.session);
  std::ifstream in(file, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  check(text.find("\npads 6 3\n") != std::string::npos, "the recording names its pads");
  set_env("SEGARECOMP_RECORD", nullptr);
  set_env("SEGARECOMP_REPLAY", file);
  for (const uint32_t slice : {1U, 64U}) {
    Run rp;   // three-button pads until the session says otherwise
    check(genesis_session_from_environment(&rp.session, rp.rt.get(), &rp.digest, error, sizeof error) == 1, "replay installs");
    drive(rp, slice, 0U, false);
    if (!rp.session.verified) std::printf("  %s\n", rp.session.message);
    check(rp.session.verified && rp.rt->pad_type[0] == GENESIS_PAD_SIX_BUTTON && rp.rt->pad_type[1] == GENESIS_PAD_THREE_BUTTON, "the replay is verified with the recorded pads");
    check(rp.rt->d[1] == rec.rt->d[1], "the program read the same buttons");
    genesis_session_finish(&rp.session);
  }
  set_env("SEGARECOMP_REPLAY", nullptr);
  std::remove(file);
}
}  // namespace

int main() {
  protocol();
  timeout();
  lines();
  choices();
  snapshots();
  mods();
  sessions();
  if (failures != 0) { std::printf("%d failure(s)\n", failures); return 1; }
  std::printf("genesis_six_button_pad_test: ok\n");
  return 0;
}
