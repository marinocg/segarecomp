// SEG-153-T085 (ADR 0355): the two ABI minor 7 services of the Genesis mod scheduler in isolation: SegaGenesisFeatures::asset (the package's own data assets, by payload path, through the
// adapter's on-demand loader: the scheduler does no file I/O) and
// SegaGenesisFeatures::rumble (output.rumble: staged per port, the latest request of a callback wins, committed only with a callback that did not fault, presentation-only).
// A native ABI 2 provider on a project-authored synthetic program; no ROM, no clock.
#include "mod_scheduler.h"
#include "runtime.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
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

constexpr uint32_t bit(uint32_t phase) { return 1U << phase; }
constexpr uint64_t cap(unsigned id) { return uint64_t{1} << id; }
constexpr uint64_t kRumble = cap(SEGA_MOD_CAP_OUTPUT_RUMBLE);

GenesisControlTransfer dispatch(GenesisRuntime *rt) { return genesis_runtime_retire_m68k_instruction(rt, 4U, rt->pc); }

struct Request {
  uint32_t port, low, high, ms;
};

const uint8_t kArt[] = {1, 2, 3, 4, 5, 250};
const uint8_t kTable[] = {9};

struct Rig {
  std::unique_ptr<GenesisRuntime> rt = std::make_unique<GenesisRuntime>();
  std::unique_ptr<GenesisModScheduler> sched = std::make_unique<GenesisModScheduler>();
  SegaModProvider provider{};
  std::function<void(const SegaModHost *, const SegaGenesisFeatures *)> body;
  std::function<int(const SegaModHost *, const SegaGenesisFeatures *)> init_body;
  std::vector<GenesisModAsset> assets;
  std::vector<std::vector<uint8_t>> bytes;   // what the fake loader serves per declared index (empty = missing)
  std::vector<int> loader_status;            // per index: SEGA_MOD_OK unless set
  std::vector<uint32_t> loader_calls;
  bool with_loader = true;
  std::vector<Request> committed;
  std::string rejection;
  static void phase(void *state, const SegaModHost *host) {
    auto *r = static_cast<Rig *>(state);
    if (r->body) r->body(host, static_cast<const SegaGenesisFeatures *>(host->platform_features));
  }
  static int init(void *state, const SegaModHost *host) {
    auto *r = static_cast<Rig *>(state);
    return r->init_body ? r->init_body(host, static_cast<const SegaGenesisFeatures *>(host->platform_features)) : 0;
  }
  static int load(void *ctx, uint32_t index, const uint8_t **d, uint32_t *n) {
    auto *r = static_cast<Rig *>(ctx);
    if (index >= r->assets.size()) return SEGA_MOD_E_ASSET_UNDECLARED;
    if (r->loader_calls.size() < r->assets.size()) r->loader_calls.resize(r->assets.size());
    ++r->loader_calls[index];
    if (index < r->loader_status.size() && r->loader_status[index] != SEGA_MOD_OK) return r->loader_status[index];
    *d = r->bytes[index].data();
    *n = static_cast<uint32_t>(r->bytes[index].size());
    return SEGA_MOD_OK;
  }
  static void sink(void *ctx, uint32_t port, uint32_t low, uint32_t high, uint32_t ms) { static_cast<Rig *>(ctx)->committed.push_back({port, low, high, ms}); }
  bool attach(uint64_t required, uint64_t optional, bool with_sink = true, uint32_t phases = bit(SEGA_MOD_PHASE_FRAME_BEGIN), uint32_t asset_count_override = UINT32_MAX) {
    std::memset(static_cast<void *>(rt.get()), 0, sizeof(GenesisRuntime));
    rt->pc = 0x200U;
    rt->sr = 0x2700U;
    rt->devices.vdp.registers[1] = 0x44;
    rt->devices.vdp.registers[12] = 0x81;
    provider = SegaModProvider{};
    provider.size = sizeof provider;
    provider.abi_major = SEGA_MOD_ABI_MAJOR;
    provider.platform = SEGA_MOD_PLATFORM_GENESIS;
    provider.name = "asset-rumble";
    provider.phase = Rig::phase;
    provider.init = Rig::init;
    GenesisModConfig c{};
    c.mod_id = "asset-rumble";
    c.provider = &provider;
    c.provider_state = this;
    c.phase_mask = phases;
    c.required[0] = required;
    c.optional[0] = optional;
    c.assets = assets.empty() ? nullptr : assets.data();
    c.asset_count = asset_count_override != UINT32_MAX ? asset_count_override : static_cast<uint32_t>(assets.size());
    if (with_loader) {
      c.asset_load = Rig::load;
      c.asset_ctx = this;
    }
    if (with_sink) {
      c.rumble_sink = Rig::sink;
      c.rumble_ctx = this;
    }
    const char *why = "";
    const bool ok = genesis_mod_scheduler_attach(sched.get(), rt.get(), &c, &why) == 0;
    rejection = why;
    return ok;
  }
  void frames(uint64_t n) {
    for (uint32_t slices = 0; rt->virtual_frame_count < n && slices < 4000U; ++slices)
      if (genesis_runtime_run(rt.get(), dispatch, 997U).kind != GENESIS_RUNNER_RESOURCE_LIMIT) break;
    check(rt->virtual_frame_count >= n, "the synthetic program reached the requested frame");
  }
  bool faulted() const { return sched->fault.faulted != 0U; }
  std::string cause() const { return sched->fault.cause != nullptr ? sched->fault.cause : ""; }
  ~Rig() { genesis_mod_scheduler_detach(sched.get()); }
};

void features_table() {
  check(offsetof(SegaGenesisFeatures, rumble) > offsetof(SegaGenesisFeatures, asset) && offsetof(SegaGenesisFeatures, asset) > offsetof(SegaGenesisFeatures, audio),
        "asset and rumble are appended after audio (append-only)");
  Rig none;
  const SegaGenesisFeatures *seen = nullptr;
  none.body = [&](const SegaModHost *, const SegaGenesisFeatures *f) { seen = f; };
  check(none.attach(0U, 0U), "a mod without assets and rumble attaches: " + none.rejection);
  none.frames(2);
  check(seen != nullptr && seen->size >= offsetof(SegaGenesisFeatures, rumble) + sizeof seen->rumble, "the table's size covers the minor 7 entries");
  check(seen != nullptr && seen->asset == nullptr && seen->rumble == nullptr, "no asset declared and output.rumble not granted: both entries are NULL");
}

void assets() {
  Rig r;
  r.assets = {{"assets/art.bin"}, {"assets/table.bin"}, {"assets/gone.bin"}, {"assets/bad.bin"}};
  r.bytes = {std::vector<uint8_t>(kArt, kArt + sizeof kArt), std::vector<uint8_t>(kTable, kTable + sizeof kTable), {}, {}};
  r.loader_status = {SEGA_MOD_OK, SEGA_MOD_OK, SEGA_MOD_E_ASSET_MISSING, SEGA_MOD_E_ASSET_CORRUPT};
  int init_status = -1, phase_status = -1, missing = -1, null_args = -1, gone = -1, bad = -1;
  const uint8_t *init_data = nullptr, *phase_data = nullptr;
  uint32_t init_size = 0, phase_size = 0;
  r.init_body = [&](const SegaModHost *, const SegaGenesisFeatures *f) {
    init_status = f->asset != nullptr ? f->asset("assets/art.bin", &init_data, &init_size) : -2;
    const uint8_t *d = nullptr;
    uint32_t n = 0;
    gone = f->asset("assets/gone.bin", &d, &n);
    bad = f->asset("assets/bad.bin", &d, &n);
    return 0;
  };
  r.body = [&](const SegaModHost *, const SegaGenesisFeatures *f) {
    const uint8_t *d = nullptr;
    uint32_t n = 0;
    phase_status = f->asset("assets/table.bin", &phase_data, &phase_size);
    missing = f->asset("assets/none.bin", &d, &n);
    (void)f->asset("../assets/art.bin", &d, &n);   // a path is a lookup key: nothing outside the declarations resolves
    null_args = f->asset(nullptr, &d, &n) == SEGA_MOD_E_RANGE && f->asset("assets/art.bin", nullptr, &n) == SEGA_MOD_E_RANGE && f->asset("assets/art.bin", &d, nullptr) == SEGA_MOD_E_RANGE;
  };
  check(r.attach(0U, 0U), "a mod with two data assets attaches without any capability: " + r.rejection);
  r.frames(2);
  check(init_status == SEGA_MOD_OK && init_data == r.bytes[0].data() && init_size == sizeof kArt, "init reads an asset: the loader's bytes and size");
  check(phase_status == SEGA_MOD_OK && phase_data == r.bytes[1].data() && phase_size == 1U, "a phase callback reads another asset by its payload path");
  check(missing == SEGA_MOD_E_ASSET_UNDECLARED, "an undeclared path is SEGA_MOD_E_ASSET_UNDECLARED");
  check(gone == SEGA_MOD_E_ASSET_MISSING && bad == SEGA_MOD_E_ASSET_CORRUPT, "the loader's missing / corrupt statuses reach the provider unchanged");
  check(r.loader_calls.size() == 4U && r.loader_calls[0] == 1U && r.loader_calls[1] >= 1U, "only requested indices reach the loader, and only on request");
  check(null_args == 1, "NULL arguments are SEGA_MOD_E_RANGE");
  check(!r.faulted(), "a failed lookup is a status, never a fault");

  Rig over;
  over.assets = {{"a"}};
  over.bytes = {{1}};
  check(!over.attach(0U, 0U, true, bit(SEGA_MOD_PHASE_FRAME_BEGIN), GENESIS_MOD_ASSETS_MAX + 1U) && over.rejection == "E_ASSET_TABLE", "more than the schema's asset count is refused: " + over.rejection);
  Rig null_table;
  check(!null_table.attach(0U, 0U, true, bit(SEGA_MOD_PHASE_FRAME_BEGIN), 2U) && null_table.rejection == "E_ASSET_TABLE", "a count without a table is refused: " + null_table.rejection);
  Rig no_loader;
  no_loader.assets = {{"a"}};
  no_loader.bytes = {{1}};
  no_loader.with_loader = false;
  check(!no_loader.attach(0U, 0U) && no_loader.rejection == "E_ASSET_TABLE", "declared assets without a loader are refused: " + no_loader.rejection);
}

void rumble() {
  {
    Rig r;
    uint64_t calls = 0;
    r.body = [&](const SegaModHost *host, const SegaGenesisFeatures *f) {
      ++calls;
      if (host->frame == 1U) {
        (void)f->rumble(1U, 100U, 200U, 300U);
        (void)f->rumble(1U, 65535U, 0U, 2000U);   // the latest request of the callback wins
        (void)f->rumble(2U, 0U, 0U, 0U);          // a stop is a request too
      }
    };
    check(r.attach(kRumble, 0U), "output.rumble attaches: " + r.rejection);
    r.frames(3);
    check(!r.faulted(), "valid requests do not fault");
    check(r.committed.size() == 2U, "one committed request per requesting port: " + std::to_string(r.committed.size()));
    if (r.committed.size() == 2U) {
      check(r.committed[0].port == 1U && r.committed[0].low == 65535U && r.committed[0].high == 0U && r.committed[0].ms == 2000U, "port 1: the latest request");
      check(r.committed[1].port == 2U && r.committed[1].ms == 0U, "port 2: the stop");
    }
    check(r.sched->rumble_requests == 2U, "the committed requests are counted");
    check(calls >= 2U, "the provider ran");
  }
  {   // optional and unsupported-free: output.rumble is supported, so an optional request is granted
    Rig r;
    const SegaGenesisFeatures *seen = nullptr;
    r.body = [&](const SegaModHost *, const SegaGenesisFeatures *f) { seen = f; };
    check(r.attach(0U, kRumble), "optional output.rumble attaches: " + r.rejection);
    r.frames(2);
    check(seen != nullptr && seen->rumble != nullptr, "optional output.rumble is granted (the scheduler supports it)");
  }
  {   // no sink: the request is committed and counted, nothing else happens
    Rig r;
    r.body = [&](const SegaModHost *, const SegaGenesisFeatures *f) { (void)f->rumble(1U, 1U, 1U, 1U); };
    check(r.attach(kRumble, 0U, false), "attaches without a sink: " + r.rejection);
    r.frames(2);
    check(!r.faulted() && r.sched->rumble_requests >= 1U && r.committed.empty(), "a headless program counts requests and drives nothing");
  }
  {   // a fault and a detach stop a rumble the mod left running; a stop request clears it (nothing to cancel)
    Rig r;
    r.body = [&](const SegaModHost *host, const SegaGenesisFeatures *f) {
      if (host->frame == 1U) (void)f->rumble(1U, 1000U, 2000U, 1500U);
      if (host->frame == 3U) (void)f->rumble(9U, 0U, 0U, 0U);   // a range fault
    };
    check(r.attach(kRumble, 0U), "attaches: " + r.rejection);
    r.frames(5);
    check(r.faulted() && r.committed.size() == 2U && r.committed[1].port == 1U && r.committed[1].low == 0U && r.committed[1].high == 0U && r.committed[1].ms == 0U,
          "the fault stops the rumble left running on port 1");
    Rig d;
    d.body = [&](const SegaModHost *host, const SegaGenesisFeatures *f) { if (host->frame == 1U) { (void)f->rumble(2U, 5U, 5U, 800U); (void)f->rumble(1U, 0U, 0U, 0U); } };
    check(d.attach(kRumble, 0U), "attaches: " + d.rejection);
    d.frames(3);
    genesis_mod_scheduler_detach(d.sched.get());
    check(d.committed.size() == 3U && d.committed[2].port == 2U && d.committed[2].ms == 0U, "detaching stops only the port still rumbling (port 1 was already stopped)");
  }
  const struct { Request q; const char *what; } bad[] = {
      {{0U, 1U, 1U, 1U}, "port 0"}, {{3U, 1U, 1U, 1U}, "port 3"}, {{1U, 65536U, 0U, 1U}, "low above 65535"}, {{1U, 0U, 65536U, 1U}, "high above 65535"}, {{1U, 1U, 1U, 2001U}, "a duration above 2000 ms"}};
  for (const auto &b : bad) {
    Rig r;
    int status = SEGA_MOD_OK;
    r.body = [&](const SegaModHost *, const SegaGenesisFeatures *f) {
      (void)f->rumble(2U, 5U, 5U, 5U);   // staged before the violation: discarded with the faulting callback
      status = f->rumble(b.q.port, b.q.low, b.q.high, b.q.ms);
    };
    check(r.attach(kRumble, 0U), "attaches: " + r.rejection);
    r.frames(2);
    check(status == SEGA_MOD_E_RANGE && r.faulted() && r.cause() == "range", std::string(b.what) + " is a range fault: " + r.cause());
    check(r.committed.empty(), std::string(b.what) + ": nothing of the faulting callback is committed");
  }
}

}  // namespace

int main() {
  features_table();
  assets();
  rumble();
  if (failures != 0) {
    std::printf("genesis_mod_asset_rumble_tests: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("genesis_mod_asset_rumble_tests: ok\n");
  return 0;
}
