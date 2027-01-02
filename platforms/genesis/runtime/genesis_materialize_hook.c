/*
 * SEG-032-T008 (ADR 0073): the build-time Z80 image materialization pass. `segarecomp build` links this file in place of
 * genesis_sound_hook.c (same generated units, same image registry, same runtime, same devices) and runs the program headless from
 * reset with no input under a finite instruction budget and a wall timeout. It observes only generic hardware events: the image
 * epochs (the runnable transition after a reset/upload epoch). A known image executes generated-native; an unknown activation
 * signature makes the Z80 machine stop with z80_unknown_image after this file has written the snapshot. The pass never decodes
 * a Z80 byte. Options arrive via environment variables so the generated argv ABI is unchanged:
 *   SEGARECOMP_MATERIALIZE_DIR     private work directory (required)
 *   SEGARECOMP_MATERIALIZE_FRAMES  observation window in virtual frames (> 0, required)
 *   SEGARECOMP_MATERIALIZE_KEEP_ISOLATED  set: an unregistered image uploaded while the sound CPU is isolated is not reported (ADR 0376: the
 *                                  image bound is spent; the CPU simply stays isolated, as in the product)
 * ADR 0434: a cartridge that waits for a button with one image (a menu before the game) uploads its real driver only afterwards. When the window ends
 * with a single image seen, the pass goes on for the same time again with Start pressed now and then, and stops there as soon as anything but an
 * unknown image ends it. What the extension finds is added; what ends it is not reported as the window's outcome.
 * Files written to the directory: pass.report (line oriented, see below) and, only for an unknown image, unknown.ram (8,192 bytes)
 * and unknown.written (1,024 bytes). pass.report:
 *   outcome <window_complete|guest_stop|guest_complete|budget_exhausted|unknown_image|z80_code_mismatch|z80_stop|io_error>
 *   frames <virtual frames reached>      dispatches <retired dispatches>
 *   sound_fault <z80_code_mismatch|z80_native_driver_fault> <epochs seen> <master ticks>     (only when the sound CPU was isolated)
 *   sound_recovered <recoveries> <epochs seen at the first recovered fault> <its master ticks>   (ADR 0376: only when a later upload re-armed it)
 *   native <driver> <version> <fault|none> <commands> <sequences> <dac samples> <ticks> <missed ticks> <activations>   (ADR 0291: only when
 *       a verified native replacement served an image; aggregates only)
 *   epoch <ordinal> <64 hex: activation signature> <extent count>      (one line per epoch, activation order)
 * SEG-028-T005 (ADR 0077): for outcome guest_stop the pass also writes the private stop record stop.ram: 4-byte big-endian stop PC,
 * 4-byte big-endian stop class, then the 64 KiB work RAM (the SEGARECOMP_STOP_WORK_RAM_DUMP layout of frame_capture_main_hook.c).
 * `segarecomp build` consumes it only to propose ADR 0049 immutable-copy aliases; it is never reported.
 * SEG-031 (ADR 0080): a pass program compiled with SEGARECOMP_Z80_EXECUTION_COVERAGE (a measurement build, never the default) also
 * honours SEGARECOMP_Z80_COVERAGE_DIR: every Z80 instruction that begins is keyed by (materialized image identity, PC)
 * (z80_execution_coverage.h); the directory receives the PRIVATE canonical list z80-coverage.txt (identity hex8, PC hex4, ascending)
 * and stderr one sanitized Z80_COVERAGE_SUMMARY line (counts only). pass.report is unchanged.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "genesis_sound.h"
#if defined(SEGARECOMP_Z80_EXECUTION_COVERAGE)
#include "segarecomp/codegen/c11/runtime/z80_execution_coverage.h"
static Z80ExecutionCoverage g_z80_coverage; /* large: static storage, zero-initialized */

static int pass_write_z80_coverage(const char *dir) {
  char path[1024];
  uint32_t order[Z80_COVERAGE_MAX_IMAGES], n, k;
  FILE *file;
  const int written = snprintf(path, sizeof(path), "%s/z80-coverage.txt", dir);
  if (written < 0 || (size_t)written >= sizeof(path)) return 1;
  file = fopen(path, "wb");
  if (file == NULL) return 1;
  for (n = 0U; n < g_z80_coverage.image_count; ++n) order[n] = n;
  for (n = 1U; n < g_z80_coverage.image_count; ++n)
    for (k = n; k > 0U && g_z80_coverage.identities[order[k - 1U]] > g_z80_coverage.identities[order[k]]; --k) {
      const uint32_t t = order[k];
      order[k] = order[k - 1U];
      order[k - 1U] = t;
    }
  for (n = 0U; n < g_z80_coverage.image_count; ++n)
    for (k = 0U; k < 65536U; ++k)
      if (z80_execution_coverage_contains(&g_z80_coverage, order[n], (uint16_t)k))
        fprintf(file, "%08x %04x\n", (unsigned)g_z80_coverage.identities[order[n]], (unsigned)k);
  fprintf(stderr,
          "Z80_COVERAGE_SUMMARY {\"images\":%u,\"distinct_pcs\":%llu,\"retirements\":%llu,\"unknown_identity\":%llu,"
          "\"identity_overflow\":%llu}\n",
          (unsigned)g_z80_coverage.image_count, (unsigned long long)z80_execution_coverage_distinct(&g_z80_coverage, Z80_COVERAGE_MAX_IMAGES),
          (unsigned long long)g_z80_coverage.retirements, (unsigned long long)g_z80_coverage.unknown_identity,
          (unsigned long long)g_z80_coverage.identity_overflow);
  return fclose(file) != 0 ? 1 : 0;
}
#endif

GenesisControlTransfer genesis_sound_hook_run(GenesisRuntime *runtime, GenesisDispatchFunction dispatch, uint32_t dispatch_allowance);

#define PASS_MAX_EPOCHS 4096U

typedef struct PassEpoch {
  uint8_t signature[32];
  uint32_t extents;
} PassEpoch;

static struct {
  const char *dir;
  GenesisRuntime *runtime;
  PassEpoch epochs[PASS_MAX_EPOCHS];
  uint32_t count;
  int io_error;
  int overflow;
} g_pass;

static int pass_parse_u64(const char *text, uint64_t *out) {
  char *end = NULL;
  size_t index;
  if (text == NULL || text[0] == '\0') return 1;
  for (index = 0; text[index] != '\0'; ++index)
    if (text[index] < '0' || text[index] > '9') return 1;
  errno = 0;
  *out = (uint64_t)strtoull(text, &end, 10);
  return (errno != 0 || end == NULL || *end != '\0') ? 1 : 0;
}

static int pass_write(const char *name, const uint8_t *data, size_t size) {
  char path[1024];
  FILE *file;
  int written = snprintf(path, sizeof(path), "%s/%s", g_pass.dir, name);
  if (written < 0 || (size_t)written >= sizeof(path)) return 1;
  file = fopen(path, "wb");
  if (file == NULL) return 1;
  written = fwrite(data, 1U, size, file) == size ? 0 : 1;
  return (fclose(file) != 0) ? 1 : written;
}

static void pass_on_epoch(void *context, const GenesisZ80EpochEvent *event) {
  PassEpoch *slot;
  (void)context;
  if (g_pass.count >= PASS_MAX_EPOCHS) { g_pass.overflow = 1; return; }
  slot = &g_pass.epochs[g_pass.count++];
  genesis_z80_activation_signature(event->ram, event->written_bitmap, &slot->extents, slot->signature);
}

static void pass_on_unknown(void *context, uint32_t epoch_ordinal, const uint8_t *ram, const uint8_t *written) {
  (void)context;
  (void)epoch_ordinal;
  if (pass_write("unknown.ram", ram, GENESIS_Z80_RAM_BYTES) != 0 ||
      pass_write("unknown.written", written, GENESIS_Z80_RAM_BYTES / 8U) != 0)
    g_pass.io_error = 1;
}

static int pass_write_stop_record(const GenesisRuntime *runtime, uint32_t stop_class) {
  static uint8_t record[8U + sizeof(runtime->work_ram)];
  const uint32_t pc = runtime->pc;
  record[0] = (uint8_t)(pc >> 24); record[1] = (uint8_t)(pc >> 16); record[2] = (uint8_t)(pc >> 8); record[3] = (uint8_t)pc;
  record[4] = (uint8_t)(stop_class >> 24); record[5] = (uint8_t)(stop_class >> 16);
  record[6] = (uint8_t)(stop_class >> 8); record[7] = (uint8_t)stop_class;
  memcpy(record + 8U, runtime->work_ram, sizeof(runtime->work_ram));
  return pass_write("stop.ram", record, sizeof(record));
}

/* ADR 0434 */
#define PASS_START_EVERY 90U     /* frames from one press to the next */
#define PASS_START_HELD 6U
#define PASS_START_MAX_IMAGES 4U /* half of what a registry holds */
static uint32_t pass_distinct_images(void) {
  uint32_t i, k, n = 0U;
  for (i = 0U; i < g_pass.count; ++i) {
    if (g_pass.epochs[i].extents == 0U && i != 0U) continue; /* a plain restart */
    for (k = 0U; k < i && memcmp(g_pass.epochs[k].signature, g_pass.epochs[i].signature, 32U) != 0; ++k) { }
    if (k == i) ++n;
  }
  return n;
}

static int pass_write_report(const char *outcome, uint64_t frames, uint64_t dispatches, const GenesisZ80Machine *machine, int report_fault) {
  char path[1024];
  FILE *file;
  uint32_t index, byte;
  int written = snprintf(path, sizeof(path), "%s/pass.report", g_pass.dir);
  if (written < 0 || (size_t)written >= sizeof(path)) return 1;
  file = fopen(path, "wb");
  if (file == NULL) return 1;
  fprintf(file, "outcome %s\nframes %llu\ndispatches %llu\n", outcome, (unsigned long long)frames, (unsigned long long)dispatches);
  if (report_fault && genesis_z80_machine_sound_faulted(machine))  /* the sound CPU was isolated (contract section 18, ADR 0291); the run continued */
    fprintf(file, "sound_fault %s %u %llu\n", machine->sound_fault == GENESIS_DIAG_Z80_NATIVE_DRIVER_FAULT ? "z80_native_driver_fault" : "z80_code_mismatch",
            (unsigned)machine->sound_fault_epoch, (unsigned long long)machine->sound_fault_master_ticks);
  if (report_fault && machine->first_recovered_epoch != 0U)  /* ADR 0376: an isolated sound CPU that a later upload of another image started again */
    fprintf(file, "sound_recovered %u %u %llu\n", (unsigned)machine->sound_recoveries, (unsigned)machine->first_recovered_epoch,
            (unsigned long long)machine->first_recovered_master_ticks);
  if (machine->native_driver != NULL && machine->native_activations != 0U) {
    GenesisZ80NativeReport native;
    machine->native_driver->report(machine->native_driver->context, &native);
    fprintf(file, "native %s %s %s %llu %llu %llu %llu %llu %u\n", native.driver, native.version[0] != '\0' ? native.version : "unknown", native.fault,
            (unsigned long long)native.commands, (unsigned long long)native.sequences, (unsigned long long)native.dac_samples,
            (unsigned long long)native.ticks, (unsigned long long)native.missed_ticks, (unsigned)native.activations);
  }
  for (index = 0U; index < g_pass.count; ++index) {
    fprintf(file, "epoch %u ", (unsigned)(index + 1U));
    for (byte = 0U; byte < 32U; ++byte) fprintf(file, "%02x", (unsigned)g_pass.epochs[index].signature[byte]);
    fprintf(file, " %u\n", (unsigned)g_pass.epochs[index].extents);
  }
  return fclose(file) != 0 ? 1 : 0;
}

GenesisControlTransfer genesis_sound_hook_run(GenesisRuntime *runtime, GenesisDispatchFunction dispatch, uint32_t dispatch_allowance) {
  uint64_t frames = 0U, dispatches = 0U, window_ticks;
  int extended = 0;
  const char *outcome = "budget_exhausted";
  GenesisControlTransfer transfer;
  GenesisZ80Machine *machine;
  memset(&transfer, 0, sizeof(transfer));
  if (getenv("SEGARECOMP_MATERIALIZE_DIR") == NULL || pass_parse_u64(getenv("SEGARECOMP_MATERIALIZE_FRAMES"), &frames) != 0 ||
      frames == 0U) {
    fprintf(stderr, "materialization pass: malformed options\n");
    exit(3);
  }
  g_pass.dir = getenv("SEGARECOMP_MATERIALIZE_DIR");
  g_pass.runtime = runtime;
  machine = genesis_sound_attach(runtime);
  machine->on_unknown_image = pass_on_unknown;
  machine->discover_while_isolated = getenv("SEGARECOMP_MATERIALIZE_KEEP_ISOLATED") == NULL;
  runtime->z80_epoch.on_epoch = pass_on_epoch;
#if defined(SEGARECOMP_Z80_EXECUTION_COVERAGE)
  if (getenv("SEGARECOMP_Z80_COVERAGE_DIR") != NULL) z80_execution_coverage_attach(&g_z80_coverage, &machine->cpu);
#endif
  window_ticks = frames * GENESIS_NTSC_MASTER_TICKS_PER_FRAME;
  /* The pass observes the console the product runs (region, H-interrupt policy), not the default one. */
  if (genesis_runtime_configure_run(runtime, &transfer) != 0) {
    outcome = "guest_stop";
    if (pass_write_stop_record(runtime, (uint32_t)transfer.stop.stop_class) != 0) g_pass.io_error = 1;
    dispatch_allowance = 0U;
  }
  while (dispatches < dispatch_allowance) {
    transfer = genesis_runtime_step(runtime, dispatch);
    ++dispatches;
    if (g_pass.io_error || g_pass.overflow) { outcome = "io_error"; break; }
    if (transfer.kind == GENESIS_COMPLETE) { outcome = "guest_complete"; break; }
    if (transfer.kind == GENESIS_STOP) {
      if (transfer.stop.stop_class == GENESIS_STOP_UNSUPPORTED_Z80_EXECUTION) {
        const int diagnostic = (int)transfer.stop.diagnostic_category;
        outcome = diagnostic == (int)GENESIS_DIAG_Z80_UNKNOWN_IMAGE ? "unknown_image"
                  : diagnostic == (int)GENESIS_DIAG_Z80_CODE_MISMATCH ? "z80_code_mismatch" : "z80_stop";
      } else {
        outcome = "guest_stop";
        if (!extended && pass_write_stop_record(runtime, (uint32_t)transfer.stop.stop_class) != 0) g_pass.io_error = 1;
      }
      break;
    }
    if (extended) {
      const uint64_t since = runtime->scheduler.master_ticks / GENESIS_NTSC_MASTER_TICKS_PER_FRAME - frames;
      runtime->pad1 = since % PASS_START_EVERY < PASS_START_HELD ? (uint16_t)GENESIS_PAD_START : 0U;
      if (since >= frames || pass_distinct_images() >= PASS_START_MAX_IMAGES || genesis_z80_machine_sound_faulted(machine)) break;
    } else if (runtime->scheduler.master_ticks >= window_ticks) {
      outcome = "window_complete";
      if (g_pass.count == 0U || pass_distinct_images() != 1U || genesis_z80_machine_sound_faulted(machine)) break;
      extended = 1;
    }
  }
  if (extended && strcmp(outcome, "unknown_image") != 0) {
    outcome = "window_complete";
    memset(&transfer, 0, sizeof(transfer));
  }
  runtime->z80_epoch.on_epoch = NULL;
  machine->on_unknown_image = NULL;
  if (g_pass.io_error || g_pass.overflow) outcome = "io_error";
  if (pass_write_report(outcome, runtime->scheduler.master_ticks / GENESIS_NTSC_MASTER_TICKS_PER_FRAME, dispatches, machine,
                        !extended) != 0) exit(4);
#if defined(SEGARECOMP_Z80_EXECUTION_COVERAGE)
  if (getenv("SEGARECOMP_Z80_COVERAGE_DIR") != NULL && pass_write_z80_coverage(getenv("SEGARECOMP_Z80_COVERAGE_DIR")) != 0) exit(4);
#endif
  if (strcmp(outcome, "io_error") == 0) exit(4);
  if (transfer.kind != GENESIS_STOP && transfer.kind != GENESIS_COMPLETE) {
    memset(&transfer, 0, sizeof(transfer));
    transfer.kind = GENESIS_RUNNER_RESOURCE_LIMIT;
    transfer.next_pc = runtime->pc;
    transfer.runner_dispatch_count = (uint32_t)(dispatches >= UINT32_MAX ? UINT32_MAX - 1U : dispatches);
  }
  return transfer;
}
