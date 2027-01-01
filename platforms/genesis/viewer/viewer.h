#ifndef SEGARECOMP_VIEWER_GENESIS_VIEWER_H
#define SEGARECOMP_VIEWER_GENESIS_VIEWER_H

/*
 * SEG-007-T254: optional host-side Genesis viewer core. Owns ONLY host
 * cooperation slices, completed-frame presentation pacing, and window-close
 * polling. It never advances guest time, never reads wall time into guest
 * state, and never touches VDP/IRQ/device state: the only runtime mutation is
 * genesis_runtime_run() itself, which is identical to headless execution.
 * Clock, sleeper, and presenter are injected so tests use fakes and the
 * headless runtime never links this library.
 */
#include <stdint.h>

#include "runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GenesisViewerHost {
  void *ctx;
  uint64_t (*now_ns)(void *ctx);            /* monotonic clock */
  void (*sleep_ns)(void *ctx, uint64_t ns); /* may be NULL only if unthrottled */
  int (*present)(void *ctx, const GenesisFrameArtifact *frame); /* 0 == ok */
  int (*window_closed)(void *ctx);          /* pumps events; nonzero == closed */
  uint16_t (*pad1)(void *ctx);              /* optional GENESIS_PAD_* mask; NULL == released */
  /* SEG-032-T009: optional. Called after every completed slice (a pure observer of the runtime, e.g. the audio drain: it must not
   * mutate guest state and never feeds host time back). NULL == none. */
  void (*after_slice)(void *ctx, GenesisRuntime *runtime);
  /* SEG-055: Player 2 (port 2) GENESIS_PAD_* mask, independent of pad1; NULL == released. */
  uint16_t (*pad2)(void *ctx);
  /* ADR 0426: optional. Fills the pad wanted in each port; asked before every slice, so a changed setting acts at once. NULL == the runtime's own choice. */
  void (*pad_types)(void *ctx, const GenesisRuntime *runtime, GenesisPadType out[2]);
  /* SEG-131: optional. Returns nonzero once after the host replaced the machine state (save-state load, rewind): the guest clock and frame counters then
   * jumped, so the loop re-bases its pacing and presentation baselines on the restored machine instead of treating the jump as frames to wait for. */
  int (*discontinuity)(void *ctx);
} GenesisViewerHost;

typedef struct GenesisViewerOptions {
  uint8_t unthrottled;       /* presentation policy only */
  uint32_t slice_dispatches; /* guest dispatches per host slice, > 0 */
} GenesisViewerOptions;

/* Fixed key maps (SDL3 viewer). Player 1: arrows = D-pad, Z = A, X = B, C = C, Return = Start. Player 2
 * (SEG-055): I/K/J/L = Up/Down/Left/Right, U = A, O = B, P = C, Right Shift = Start. The configurable keys (sv_settings.h) add the six-button pad's X, Y, Z and Mode. Pure translation of held-key flags to a GENESIS_PAD_* mask,
 * kept free of SDL types so it is testable without a window. */
typedef struct GenesisViewerKeys {
  uint8_t up, down, left, right, a, b, c, start; /* nonzero == held */
  uint8_t x, y, z, mode;                         /* ADR 0426: read only by a six-button pad */
} GenesisViewerKeys;
uint16_t genesis_viewer_pad_from_keys(const GenesisViewerKeys *keys);

#define GENESIS_VIEWER_DEFAULT_SLICE UINT32_C(500)
/* A wake later than this many frame periods resynchronizes the schedule. */
#define GENESIS_VIEWER_MAX_LATE_PERIODS UINT64_C(4)

/* Parses viewer flags from argv. Recognized: --viewer-unthrottled,
 * --viewer-slice <n>. Unknown args are ignored (left to the caller).
 * Returns 0 on success, -1 on malformed/zero/overflowing option. */
int genesis_viewer_options_parse(int argc, const char *const *argv, GenesisViewerOptions *out);

/* Accumulated-deadline frame pacer with exact rational NTSC period. */
typedef struct GenesisPacer {
  uint64_t deadline_ns;
  uint64_t rem;
  uint64_t last_now_ns;
  uint8_t started;
  uint8_t unthrottled;
  uint32_t sleep_calls;
  uint32_t resyncs;
} GenesisPacer;

void genesis_pacer_init(GenesisPacer *pacer, int unthrottled);
uint64_t genesis_pacer_period_floor_ns(void);

/* Called once per virtual frame boundary the guest crosses (SEG-055: whether or not that frame could be rendered).
 * Sleeps until the accumulated deadline (unless unthrottled/late), then advances the deadline by one
 * period. Returns 0 on success, -1 (state unmodified) on null args or a
 * non-monotonic clock. */
int genesis_pacer_wait(GenesisPacer *pacer, const GenesisViewerHost *host);

/* SEG-078-T001: the same pacer for a machine whose frame length is not the Genesis constant (the Sega CD machine derives it from its own
 * vertical-blank timeline). The exact period frame_units / units_per_second seconds is reduced by its gcd; `num / den` receives the period
 * in nanoseconds (-1: zero argument, or the reduced period does not fit - never rounded). genesis_pacer_wait is this with the Genesis
 * NTSC constants. */
int genesis_pacer_period(uint64_t frame_units, uint64_t units_per_second, uint64_t *num, uint64_t *den);
int genesis_pacer_wait_period(GenesisPacer *pacer, const GenesisViewerHost *host, uint64_t frame_units, uint64_t units_per_second);

typedef enum GenesisViewerOutcome {
  GENESIS_VIEWER_GUEST_STOP = 1,      /* guest GENESIS_STOP */
  GENESIS_VIEWER_GUEST_COMPLETE = 2,  /* guest GENESIS_COMPLETE */
  GENESIS_VIEWER_RUNNER_EXHAUSTED = 3,/* total dispatch allowance used up */
  GENESIS_VIEWER_WINDOW_CLOSED = 4,
  GENESIS_VIEWER_INVALID_ARGUMENT = 5,
  GENESIS_VIEWER_HOST_ERROR = 6       /* present/clock failure */
} GenesisViewerOutcome;

typedef struct GenesisViewerResult {
  GenesisViewerOutcome outcome;
  GenesisControlTransfer transfer; /* last runner transfer (guest stop detail) */
  uint64_t dispatches;             /* total guest dispatches executed */
  uint32_t slices;
  uint64_t frames_presented;
  uint64_t frames_paced; /* SEG-055: virtual frame boundaries throttled (independent of render success) */
} GenesisViewerResult;

/* Runs `runtime` in bounded slices. `runtime->live_frame_observer` must be
 * set by the caller. Slice exhaustion is a resumable yield: it is never a
 * guest stop or runner exhaustion, and preserves exact runtime state. */
GenesisViewerResult genesis_viewer_run(GenesisRuntime *runtime, GenesisDispatchFunction dispatch,
                                       const GenesisViewerOptions *options,
                                       const GenesisViewerHost *host, GenesisPacer *pacer,
                                       uint64_t total_dispatch_allowance);

#ifdef __cplusplus
}
#endif
#endif
