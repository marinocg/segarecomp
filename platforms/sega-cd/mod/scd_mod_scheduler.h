#ifndef SEGARECOMP_SEGA_CD_SCD_MOD_SCHEDULER_H
#define SEGARECOMP_SEGA_CD_SCD_MOD_SCHEDULER_H

/*
 * SEG-148-T005 (ADR 0329): the ONE Sega CD mod phase scheduler, shared by native C11 (ABI 2) providers and the Luau adapter (a Luau program defines the same `segarecomp_mod_provider` entry).
 *
 * It implements docs/architecture/mod-execution-phases.md for `reset`, `frame-begin`, `input`, `post-input`, `frame-end` and `render` (no function hooks: SEG-148-T004 has not run). It is the Sega CD
 * realization of that contract, deliberately not a core shared with another platform's scheduler (mod-platform-adapters.md section 4). Callbacks run from the machine's two ScdFrameHooks at the
 * vertical-blank onset, both processors stopped strictly before it: frame-end(N), render(N), frame-begin(N+1), [the onset's input sample is applied], input(N+1), post-input(N+1); `reset` and the
 * three input-side phases of frame 0 run once, before the first dispatch. The save-state barrier is strictly before an onset, so none of that onset's callbacks has run in a captured state.
 *
 * Every host service is checked against the capability, the phase, the space's current owner and the declared range. A violation is a fault: the callback's staged writes, input and log are
 * discarded, the mod is disabled for the rest of the session, one `E_MOD_FAULT` line is emitted and the guest continues unmodified. A read never synchronises or advances a device.
 * Without a scheduler attached (ScdMachine::frame_hooks == NULL) the machine is exactly what it was.
 *
 * Strict C11, no allocation outside state restore, no wall clock, no host RNG. One scheduler per process (the ABI 2 service functions carry no context pointer). One mod: Sega CD mod sets are
 * SEG-141-T008.
 */
#include <stddef.h>
#include <stdint.h>

#include <segarecomp_mod_scd.h>

#include "runtime.h" /* GenesisSha256 */
#include "scd_mod_state.h"
#include "scd_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCD_MOD_WRITE_OPS_MAX 1024U /* per callback (phases section 4) */
#define SCD_MOD_WRITE_BYTES_MAX 16384U
#define SCD_MOD_LOG_LINES_MAX 16U
#define SCD_MOD_LOG_LINE_BYTES 256U
#define SCD_MOD_RANGES_MAX 16U
#define SCD_MOD_ACCESS_READ 1U
#define SCD_MOD_ACCESS_WRITE 2U

/* SEG-145-T013 (ADR 0331): the declared audio interface of this mod, one flat row per (mapping, value). `space` is explicit and must be the writable work RAM (main.work_ram): the resolver serves no other space. */
#define SCD_MOD_AUDIO_ENTRIES_MAX 128U
#define SCD_MOD_AUDIO_COMMAND 1U
#define SCD_MOD_AUDIO_EVENT 2U
typedef struct ScdModAudioEntry {
  const char *mapping; /* the mapping id; a command mapping is "sfx" or "music" */
  const char *name;    /* the declared value name */
  uint32_t kind;       /* SCD_MOD_AUDIO_COMMAND | SCD_MOD_AUDIO_EVENT */
  uint32_t space, offset, width, value;
} ScdModAudioEntry;
typedef struct ScdModAudioRow {
  char mapping[SEGA_MOD_AUDIO_NAME_BYTES];
  char name[SEGA_MOD_AUDIO_NAME_BYTES];
  uint32_t kind, space, offset, width, value;
} ScdModAudioRow;

typedef struct ScdModRange {
  uint32_t space, offset, length, modes; /* SegaCdSpace; offsets are inside the space */
} ScdModRange;

typedef void (*ScdModLogSink)(void *context, const char *line, uint32_t length);

typedef struct ScdModConfig {
  const char *mod_id;          /* 1..64 printable ASCII */
  uint8_t identity_sha256[32]; /* the package identity */
  uint64_t required[2], optional[2]; /* capability bitsets by id */
  uint32_t memory_spaces_read, memory_spaces_write; /* bit 1 << SegaCdSpace: the spaces whose memory.read.<space> / memory.write.<space> capability the package declared */
  const SegaModProvider *provider;
  void *provider_state;
  uint32_t phase_mask; /* bit 1 << SegaModPhase; at least one of the six phases, no hook phase */
  const ScdModRange *ranges;
  uint32_t range_count;
  uint32_t state_schema; /* 0 = the mod declares none */
  ScdModLogSink log_sink;
  void *log_context;
  /* Optional observer: frame `frame` is finished (frame-end and render have run, frame-begin of the next one has not). Called whether or not the mod is enabled. It observes only. */
  void (*frame_done)(void *context, uint64_t frame);
  void *frame_done_context;
  const ScdModAudioEntry *audio; /* the declared audio mappings (copied at attach); NULL/0 = no verified audio interface */
  uint32_t audio_count;
} ScdModConfig;

typedef struct ScdModFault {
  uint32_t faulted, phase;
  uint64_t frame;
  char cause[32];
  char text[192]; /* E_MOD_FAULT cause=.. mod=.. phase=.. frame=.. */
} ScdModFault;

typedef struct ScdModStagedWrite {
  uint32_t space, offset, width, value;
} ScdModStagedWrite;

typedef struct ScdModScheduler {
  ScdModConfig config;
  ScdModRange ranges[SCD_MOD_RANGES_MAX];
  char mod_id[65];
  SegaModHost host;
  SegaCdFeatures features;
  ScdMachine *machine;
  ScdFrameHooks hooks;
  ScdModState state_codec;
  uint8_t guest_pad[2]; /* what the guest reads while `intercepting` */
  uint8_t intercepting;
  uint8_t started, disabled, in_callback;
  uint64_t onset_done; /* the vdp_onset tick whose callbacks have run (never saved: a state is captured before them) */
  uint32_t phase;
  uint64_t frame;
  uint8_t final_pad[2], previous_final[2], sampled[2];
  ScdModStagedWrite staged[SCD_MOD_WRITE_OPS_MAX];
  uint32_t staged_count, staged_bytes;
  uint8_t staged_pad[2], staged_pad_set[2];
  char staged_log[SCD_MOD_LOG_LINES_MAX][SCD_MOD_LOG_LINE_BYTES + 1U];
  uint32_t staged_log_count;
  int fault_status;
  const char *external_cause;
  ScdModFault fault;
  uint8_t render_ram[SCD_WORK_RAM_BYTES];
  uint8_t render_ram_valid;
  GenesisSha256 write_stream; /* the replay witness: every committed write since reset */
  uint64_t write_total;
  uint64_t callbacks_run;
  /* ---- the declared audio interface (SEG-145-T013) ---- */
  SegaModAudioApi audio_api;
  ScdModAudioRow audio[SCD_MOD_AUDIO_ENTRIES_MAX];
  uint32_t audio_count;
  uint32_t audio_observed[SCD_MOD_AUDIO_ENTRIES_MAX]; /* `render`: the value each event row's location held after frame-end (copied only when audio.event.read is granted) */
  uint8_t audio_observed_valid;

} ScdModScheduler;

/* The capabilities this scheduler can grant (bitset by catalogue id). */
void scd_mod_scheduler_supported(uint64_t out[2]);

/* The size of a space in bytes (0 = unknown space). */
uint32_t scd_mod_space_bytes(uint32_t space);

/* Attaches to a BIOS-image-profile machine before its first run. Returns 0, or 1 with a stable class in *rejection. */
int scd_mod_scheduler_attach(ScdModScheduler *scheduler, ScdMachine *machine, const ScdModConfig *config, const char **rejection);
void scd_mod_scheduler_detach(ScdModScheduler *scheduler);

/* The Luau adapter reports a script fault the scheduler did not see (a script error, budget, memory, stack or watchdog fault). Only meaningful inside a callback. */
void scd_mod_fault_current(const char *cause);

/* SHA-256 of the committed write stream: equal digests mean the same writes, at the same frames and phases, in the same order. */
void scd_mod_write_log_digest(const ScdModScheduler *scheduler, uint8_t out[32]);

#ifdef __cplusplus
}
#endif
#endif
