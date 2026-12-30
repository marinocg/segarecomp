/* ADR 0417: each short cut of the Genesis runtime against the full path it stands for: plain memory accesses, instruction boundaries at which nothing happens, runs of equal PSG ticks and the
 * deferred audio synchronization. Synthetic, no ROM. Strict C11. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "genesis_audio.h"
#include "runtime.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { if (++failures < 20) printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

static uint32_t g_seed = 1U;
static uint32_t rnd(uint32_t below) {
  g_seed = g_seed * 1664525U + 1013904223U;
  return (uint32_t)(((uint64_t)g_seed * below) >> 32);
}

static uint8_t g_rom[0x20000];
static const GenesisOwnedCartridgeRegion g_region = {0U, sizeof g_rom, g_rom, sizeof g_rom};

/* ---- memory ---- */

static uint32_t some_address(void) {
  switch (rnd(8U)) {
    case 0U: return rnd(sizeof g_rom);
    case 1U: return (uint32_t)sizeof g_rom - 6U + rnd(12U);
    case 2U: return 0x00FFFFF8U + rnd(8U);
    case 3U: return 0x00E00000U + (rnd(32U) << 16) + rnd(0x10000U);
    case 4U: return 0x00E00000U - 4U + rnd(8U);
    case 5U: return 0x00E0FFF8U + (rnd(32U) << 16) + rnd(12U);
    case 6U: return rnd(0x01000000U);
    default: return 0x00FF0000U + rnd(0x10000U);
  }
}

static void test_memory(void) {
  static const uint32_t widths[3] = {1U, 2U, 4U};
  GenesisRuntime *full = (GenesisRuntime *)calloc(1, sizeof *full), *fast = (GenesisRuntime *)calloc(1, sizeof *fast);
  unsigned i, answered[2] = {0U, 0U};
  if (full == NULL || fast == NULL) exit(2);
  full->owned_regions = fast->owned_regions = &g_region;
  full->owned_region_count = fast->owned_region_count = 1U;
  for (i = 0U; i < 400000U; ++i) {
    const uint32_t address = some_address(), bytes = widths[rnd(3U)], value = rnd(0xFFFFFFFFU);
    const int write = rnd(2U) != 0U;
    GenesisRuntimeStop stop;
    uint32_t a = value, b = value;
    if (!(write ? genesis_direct_write(fast, address, bytes, b) : genesis_direct_read(fast, address, bytes, &b))) continue;   /* declined: the caller makes the routed call */
    ++answered[write];
    memset(&stop, 0, sizeof stop);
    CHECK(genesis_route_access(full, address, (GenesisAccessWidth)bytes, write ? GENESIS_ACCESS_WRITE : GENESIS_ACCESS_READ, &a, &stop) == GENESIS_ACCESS_OK, "a plain access is one the router accepts");
    CHECK(write || a == b, "a plain read has the router's value");
    if (i % 64U == 0U) CHECK(memcmp(full->work_ram, fast->work_ram, sizeof full->work_ram) == 0, "a plain write leaves the router's memory");
  }
  CHECK(memcmp(full->work_ram, fast->work_ram, sizeof full->work_ram) == 0, "a plain write leaves the router's memory");
  CHECK(answered[0] > 50000U && answered[1] > 50000U, "the short cut is taken");
  fast->m68k_checkpoint.enabled = 1U;
  CHECK(!genesis_direct_write(fast, 0x00FF0000U, 2U, 1U), "a program that records its effects takes the full path");
  free(full);
  free(fast);
}

/* ---- instruction boundaries ---- */

typedef struct Calls {
  uint64_t hash, count;
} Calls;
static int log_run_to(void *context, GenesisRuntime *runtime, uint64_t master_ticks, GenesisRuntimeStop *stop) {
  Calls *calls = (Calls *)context;
  (void)runtime;
  (void)stop;
  calls->hash = (calls->hash ^ master_ticks) * UINT64_C(0x100000001b3);
  ++calls->count;
  return 0;
}

static void test_boundaries(int z80) {
  GenesisRuntime *full = (GenesisRuntime *)calloc(1, sizeof *full), *fast = (GenesisRuntime *)calloc(1, sizeof *fast);
  Calls calls[2] = {{1U, 0U}, {1U, 0U}};
  GenesisZ80Hooks hooks[2];
  unsigned i, quiet = 0U;
  if (full == NULL || fast == NULL) exit(2);
  memset(hooks, 0, sizeof hooks);
  for (i = 0U; i < 2U; ++i) {
    GenesisRuntime *r = i == 0U ? full : fast;
    r->owned_regions = &g_region;
    r->owned_region_count = 1U;
    r->a[7] = 0x00FFFF00U;
    r->pc = 0x200U;
    r->irq6_handler_present = 1U;
    r->software_exception_handler_present[GENESIS_M68K_VECTOR_LEVEL4_AUTOVECTOR] = 1U;
    hooks[i].context = &calls[i];
    hooks[i].run_to = log_run_to;
    if (z80) r->z80_hooks = &hooks[i];
  }
  for (i = 0U; i < 300000U; ++i) {
    const uint32_t cycles = 4U + 2U * rnd(rnd(50U) == 0U ? 80U : 12U);
    GenesisControlTransfer a, b;
    if (rnd(400U) == 0U) {   /* a device access between two boundaries: the interrupt enables and the sampled level change */
      uint32_t word = rnd(2U) != 0U ? 0x8164U : rnd(8U) == 0U ? 0x8014U : rnd(2U) != 0U ? 0x8004U : 0x8A00U | rnd(256U);
      uint32_t again = word;
      GenesisRuntimeStop stop;
      memset(&stop, 0, sizeof stop);
      CHECK(genesis_route_access(full, 0x00C00004U, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, &word, &stop) == genesis_route_access(fast, 0x00C00004U, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, &again, &stop), "the same device access");
    }
    if (rnd(60U) == 0U) {   /* the handler's end: the mask drops again */
      full->sr = fast->sr = (uint16_t)(rnd(4U) == 0U ? 0x2000U | rnd(8U) << 8 : 0x2000U);
      genesis_runtime_unquiet(fast);
    }
    genesis_runtime_unquiet(full);
    full->pc = fast->pc = 0x200U + 2U * (i & 63U);
    a = genesis_runtime_retire_m68k_instruction(full, cycles, full->pc);
    if (genesis_runtime_retire_quiet(fast, cycles)) {
      b = genesis_continue_at_pc(fast);
      ++quiet;
    } else {
      b = genesis_runtime_retire_m68k_instruction(fast, cycles, fast->pc);
    }
    CHECK(a.kind == b.kind && a.next_pc == b.next_pc && full->pc == fast->pc && full->sr == fast->sr && full->scheduler.master_ticks == fast->scheduler.master_ticks, "the same boundary");
    CHECK(a.stop.stop_class == 0 && b.stop.stop_class == 0 && a.stop.diagnostic_category == 0 && b.stop.diagnostic_category == 0 &&
              a.stop.c4_lowering_dimensions == GENESIS_C4_LOWERING_DIMENSIONS_NONE && b.stop.c4_lowering_dimensions == GENESIS_C4_LOWERING_DIMENSIONS_NONE &&
              a.runner_dispatch_count == 0U && b.runner_dispatch_count == 0U, "a boundary that continues carries no stop");
    memset(&a.stop, 0xA5, sizeof a.stop);   /* the next results must not depend on what the stack held */
    memset(&b.stop, 0xA5, sizeof b.stop);
    if (a.kind != GENESIS_CONTINUE_AT_PC) break;
    full->a[7] = fast->a[7] = 0x00FFFF00U;
  }
  CHECK(i == 300000U, "no boundary stops");
  CHECK(quiet > 150000U, "the short cut is taken");
  CHECK(full->virtual_frame_count > 20U, "frames were completed");
  CHECK(calls[0].hash == calls[1].hash && calls[0].count == calls[1].count && (!z80 || calls[0].count > 1000U), "the Z80 is synchronized at the same instants");
  fast->z80_hooks = full->z80_hooks;
  fast->quiet_until_ticks = full->quiet_until_ticks;
  fast->quiet_cycle_ticks = full->quiet_cycle_ticks;
  CHECK(memcmp(full, fast, sizeof *full) == 0, "the machine is the same machine");
  free(full);
  free(fast);
}

/* ---- sound ---- */

static void digest_of(const GenesisAudio *audio, uint8_t out[32]) { genesis_mixer_digest(&audio->mixer, out); }

static void test_sound(void) {
  GenesisRuntime *runtime[2];
  GenesisAudio *audio[2];
  uint8_t digest[2][32], psg[2][SN76489_STATE_BYTES];
  uint64_t now = 0U;
  unsigned i, k;
  for (k = 0U; k < 2U; ++k) {
    runtime[k] = (GenesisRuntime *)calloc(1, sizeof *runtime[k]);
    audio[k] = (GenesisAudio *)calloc(1, sizeof *audio[k]);
    if (runtime[k] == NULL || audio[k] == NULL) exit(2);
    genesis_audio_attach(audio[k], runtime[k]);
  }
  for (i = 0U; i < 60000U; ++i) {
    const uint32_t what = rnd(40U), port = rnd(4U);
    const uint64_t at = now - rnd(now < 300U ? 1U : 300U);   /* the Z80 may have been run past the instant of an access */
    const uint8_t value = what == 0U && rnd(3U) != 0U ? (uint8_t)(0x90U | rnd(4U) << 5 | 0x0FU) : (uint8_t)rnd(256U);
    uint8_t status[2] = {0U, 0U};
    for (k = 0U; k < 2U; ++k) {
      GenesisAudioHooks *hooks = &audio[k]->hooks;
      if (what <= 2U) (void)hooks->psg_write(hooks->context, runtime[k], value, at);
      else if (what <= 5U) (void)hooks->ym_write(hooks->context, runtime[k], port, value, at);
      else if (what == 6U) (void)hooks->ym_read(hooks->context, runtime[k], 0U, at, &status[k]);
    }
    CHECK(status[0] == status[1], "the same YM2612 status");
    now += 512U + rnd(100U);
    genesis_audio_sync(audio[0], now);   /* the devices at every synchronization point */
    audio[1]->hooks.sync(audio[1]->hooks.context, runtime[1], now);   /* the hook, which defers */
    CHECK(audio[1]->due_ticks == now && now - audio[1]->caught_up_ticks < GENESIS_AUDIO_CATCH_UP_TICKS, "the deferral is bounded");
    if (rnd(500U) == 0U) {
      genesis_audio_catch_up(audio[1]);
      CHECK(audio[0]->mixer.frames == audio[1]->mixer.frames && audio[0]->ym_samples == audio[1]->ym_samples && audio[0]->psg.ticks == audio[1]->psg.ticks, "caught up is where every point would be");
    }
  }
  genesis_audio_catch_up(audio[1]);
  for (k = 0U; k < 2U; ++k) {
    digest_of(audio[k], digest[k]);
    genesis_audio_psg_state(audio[k], psg[k]);
  }
  CHECK(audio[0]->mixer.fault == GENESIS_MIXER_FAULT_NONE && audio[0]->mixer.changes > 1000U, "there is sound");
  CHECK(memcmp(digest[0], digest[1], 32U) == 0 && audio[0]->mixer.frames == audio[1]->mixer.frames, "the same mixed stream");
  CHECK(memcmp(psg[0], psg[1], sizeof psg[0]) == 0 && audio[0]->ym_sample_fnv == audio[1]->ym_sample_fnv, "the same devices");
  for (k = 0U; k < 2U; ++k) {
    genesis_audio_detach(audio[k]);
    free(audio[k]);
    free(runtime[k]);
  }
}

static void test_mixer_run(void) {
  GenesisMixer *one = (GenesisMixer *)malloc(sizeof *one), *run = (GenesisMixer *)malloc(sizeof *run);
  uint64_t tick = 0U, ym = 0U;
  uint8_t digest[2][32];
  if (one == NULL || run == NULL) exit(2);
  genesis_mixer_init(one);
  genesis_mixer_init(run);
  while (tick < 400000U) {
    const uint64_t ticks = 1U + rnd(rnd(20U) == 0U ? 900U : 40U);
    const uint32_t level = rnd(SN76489_FULL_SCALE + 1U);
    uint64_t k;
    genesis_mixer_push_psg_run(run, tick * GENESIS_MIXER_PSG_TICK_MASTER, ticks, level);
    for (k = 0U; k < ticks; ++k) genesis_mixer_push_psg(one, (tick + k) * GENESIS_MIXER_PSG_TICK_MASTER, level);
    tick += ticks;
    for (; ym * GENESIS_MIXER_YM_SAMPLE_MASTER < tick * GENESIS_MIXER_PSG_TICK_MASTER; ++ym) {
      const int32_t sample = (int32_t)rnd(20000U) - 10000;
      genesis_mixer_push_ym(run, ym * GENESIS_MIXER_YM_SAMPLE_MASTER, sample, -sample);
      genesis_mixer_push_ym(one, ym * GENESIS_MIXER_YM_SAMPLE_MASTER, sample, -sample);
    }
  }
  genesis_mixer_digest(one, digest[0]);
  genesis_mixer_digest(run, digest[1]);
  CHECK(one->fault == GENESIS_MIXER_FAULT_NONE && one->frames > 70000U && one->frames == run->frames && memcmp(digest[0], digest[1], 32U) == 0, "a run of equal ticks is the ticks");
  free(one);
  free(run);
}

int main(void) {
  uint32_t i;
  for (i = 0U; i < sizeof g_rom; ++i) g_rom[i] = (uint8_t)rnd(256U);
  for (i = 0U; i < 64U; ++i) {   /* every exception vector leads to an even cartridge address */
    g_rom[i * 4U] = g_rom[i * 4U + 1U] = 0U;
    g_rom[i * 4U + 2U] = 0x04U;
    g_rom[i * 4U + 3U] = (uint8_t)(i * 2U);
  }
  test_memory();
  test_boundaries(0);
  test_boundaries(1);
  test_mixer_run();
  test_sound();
  if (failures == 0) puts("genesis_fast_path_test: ok");
  return failures != 0;
}
