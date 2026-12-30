/*
 * SEG-032-T006 (ADR 0072, contract sections 9 and 11): the Genesis sound devices as attached machine parts.
 *
 * `GenesisAudio` owns the one Sega PSG (`Sn76489`, libs/device/sega/psg) that BOTH CPUs write: the 68000 at `$C00011/13/15/17`
 * through the runtime's PSG port and the Z80 at `$7F11/13/15/17` through the Z80 view (z80_machine.c). Both reach it through
 * `runtime->audio_hooks`, so there is one device, one clock and one write order. Time is the guest master clock: the PSG runs on the
 * Z80 clock (master / 15), a write at master time T is applied after every chip tick that ends at or before `T / 15`, and the device
 * clock is monotonic (a write timestamped earlier than the device clock is applied at the device clock, contract section 9).
 * The YM2612 (libs/device/sega/ym2612: vendored ymfm behind a C ABI) is the second device, reached by both CPUs the same way; one YM clock
 * is 7 master ticks and its host-driven timers and busy flag run on that clock. The mixer joins in SEG-032-T009.
 *
 * Plain C11; compiled only into programs that carry sound (the runtime itself never includes this header).
 */
#ifndef SEGARECOMP_GENESIS_AUDIO_H
#define SEGARECOMP_GENESIS_AUDIO_H

#include "genesis_mixer.h"
#include "runtime.h"
#include "segarecomp/device/sega/psg/sn76489.h"
#include "segarecomp/device/sega/ym2612/ym2612.h"

#define GENESIS_AUDIO_TRACE_CAPACITY 64U
#define GENESIS_AUDIO_YM_TRACE_CAPACITY 512U

/* Opt-in observer of every chip access in arrival order (a test and validation seam: `kind` is 'Y' for a YM2612 port write, 'P' for a PSG byte, 'R' for a
 * YM2612 reset). It never feeds anything back into the devices or the guest. */
typedef void (*GenesisAudioWriteTap)(void *context, char kind, uint32_t port, uint8_t value, uint64_t master_ticks);
/* `tap_native` is set by a native sound-driver replacement around the accesses IT makes, so a log can tell them from the 68000's: the tap then reports 'y' / 'p'
 * (lower case) instead of 'Y' / 'P'. */

typedef struct GenesisAudio {
  GenesisAudioWriteTap write_tap;
  void *write_tap_context;
  uint8_t tap_native;
  Sn76489 psg;
  Ym2612 *ym;                    /* the YM2612 (NULL only if creation failed) */
  GenesisAudioHooks hooks;       /* installed into runtime->audio_hooks by genesis_audio_attach */
  GenesisRuntime *runtime;
  uint64_t due_ticks;            /* ADR 0417: guest time the runtime's synchronization points have reached; the devices may still be behind it (genesis_audio_catch_up). Never serialized */
  uint64_t caught_up_ticks;      /* guest time of the last catch-up */
  GenesisMixer mixer;            /* the frozen 44,100 Hz stereo s16 artifact (SEG-032-T009) */
  uint64_t psg_writes;           /* bytes delivered to the device from either CPU */
  uint64_t psg_data_before_latch;/* bytes the device ignored because no register was latched yet */
  uint64_t ym_writes;            /* YM2612 port writes delivered from either CPU */
  /* YM2612 data-write classes (SEG-032-T010 aggregate evidence): DAC data ($2A), DAC enable ($2B), key on/off ($28), timer/mode
   * ($24-$27), global/LFO (<$24, $22 etc.), channel/operator ($30+), address-port writes. Counts only. */
  uint64_t ym_class_dac, ym_class_dac_enable, ym_class_key, ym_class_timer, ym_class_global, ym_class_operator, ym_class_address;
  uint8_t ym_latched[2];
  uint64_t ym_samples;           /* native stereo samples generated so far */
  uint64_t ym_sample_fnv;        /* FNV-1a 64 over the native sample stream (determinism evidence) */
  /* Bounded diagnostic tap (determinism evidence, never audio input): the first GENESIS_AUDIO_TRACE_CAPACITY PSG deliveries in
   * arrival order, with the guest time each carried. */
  uint32_t trace_count;
  uint64_t trace_ticks[GENESIS_AUDIO_TRACE_CAPACITY];
  uint8_t trace_bytes[GENESIS_AUDIO_TRACE_CAPACITY];
  /* The same for the YM2612: port writes in arrival order (`port` 0xFF = a chip reset). */
  uint32_t ym_trace_count;
  uint64_t ym_trace_ticks[GENESIS_AUDIO_YM_TRACE_CAPACITY];
  uint8_t ym_trace_port[GENESIS_AUDIO_YM_TRACE_CAPACITY];
  uint8_t ym_trace_value[GENESIS_AUDIO_YM_TRACE_CAPACITY];
} GenesisAudio;

/* Initializes the PSG (power-on state, the library's default Sega variant) and installs the hooks. */
void genesis_audio_attach(GenesisAudio *audio, GenesisRuntime *runtime);

/* Releases the YM2612. */
void genesis_audio_detach(GenesisAudio *audio);

/* Runs the YM2612 to guest time `master_ticks` (no access). */
void genesis_audio_ym_run_to(GenesisAudio *audio, uint64_t master_ticks);

/* Runs the PSG to guest time `master_ticks` (no write): every tick is delivered to the mixer. */
void genesis_audio_psg_run_to(GenesisAudio *audio, uint64_t master_ticks);

/* Runs BOTH devices to guest time `master_ticks` (the mixer then holds every frame whose window ended). Advancing a device to a time
 * before which no access can still arrive changes no state, so any cadence of this call yields the same stream. */
void genesis_audio_sync(GenesisAudio *audio, uint64_t master_ticks);

/* ADR 0417: the runtime's synchronization points come every few hundred master ticks, about two PSG ticks. The hook only notes them and runs the devices once at least
 * GENESIS_AUDIO_CATCH_UP_TICKS are due. This call runs the devices to the noted time; everything that reads or changes them or the mixer does it first (the chip accesses here, the
 * accessors of genesis_sound.h, the snapshot codec), so nothing can tell the difference. */
#define GENESIS_AUDIO_CATCH_UP_TICKS UINT64_C(20000)
void genesis_audio_catch_up(GenesisAudio *audio);

/* Canonical PSG state serialization (determinism evidence). */
void genesis_audio_psg_state(const GenesisAudio *audio, uint8_t out[SN76489_STATE_BYTES]);

#endif
