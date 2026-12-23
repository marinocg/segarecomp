/*
 * SEG-032-T004 (ADR 0072, contract sections 2 and 9): the Genesis Z80 as a secondary CPU of the Genesis machine.
 *
 * This module owns the Z80's view of the machine: the `Z80Host` callbacks that give a generated-native Z80 image the sound
 * RAM and its mirror, the YM2612 and PSG ports, the 9-bit bank register and the banked 68K window. It is plain C11 and
 * is compiled only into programs that carry a Z80 image registry; runtime.c itself never includes a Z80 header.
 *
 * Fail closed: an access the contract does not support latches a typed diagnostic in `view_stop` (the access returns $FF /
 * is ignored, the Z80 stops at the next instruction boundary) and the machine reports it as a Genesis stop. Nothing here
 * decodes a Z80 opcode.
 */
#ifndef SEGARECOMP_GENESIS_Z80_MACHINE_H
#define SEGARECOMP_GENESIS_Z80_MACHINE_H

#include "runtime.h"
#include "segarecomp/codegen/c11/runtime/z80_runtime.h"

#define GENESIS_Z80_CLOCK_DIVIDER 15U /* master ticks per Z80 clock (contract section 1) */
#define GENESIS_Z80_BUS_WAIT_CYCLES 3U /* extra Z80 cycles per access to the 68K bus ($7F00 window / banked window) */

/* Materialization seam (SEG-032-T008, ADR 0073): called at an image epoch whose activation signature is not in the compiled
 * registry, before the typed stop. `ram` is the full snapshot, `written` the 68K-written hold-window bitmap. The machine stops
 * with z80_unknown_image after the callback returns. */
typedef void (*GenesisZ80UnknownImageFunction)(void *context, uint32_t epoch_ordinal, const uint8_t *ram, const uint8_t *written);

/* SEG-114 (ADR 0258): an alternative 68K-side view for the Z80's banked window ($8000-$FFFF). The Genesis machine reads the owned cartridge
 * regions and writes its own work RAM; a machine whose 68K bus is not the Genesis one (the Sega CD main bus) supplies this view instead.
 * `read` returns 1 and the byte, or 0 for an access the machine does not support (typed stop z80_bank_target_unsupported); `write` the
 * same. Neither may have a side effect on an unsupported access. NULL = the Genesis view (unchanged). */
typedef struct GenesisZ80BankView {
  void *context;
  int (*read)(void *context, uint32_t address24, uint8_t *value);
  int (*write)(void *context, uint32_t address24, uint8_t value);
} GenesisZ80BankView;

/* ADR 0291: a verified native replacement of one sound driver (a plain C11 re-implementation of its observable behaviour, never an interpreter of the
 * original Z80 bytes). Opt-in: a machine without it (the default, every other program) behaves exactly as before. When the image an epoch activates is
 * identified by `identify` (a catalog of verified activation signatures), the machine does not run the compiled Z80 image: `run_to` drives the
 * replacement on the same guest clock, `start` is called at every activation (a /RESET restart included), `resume` when the bus comes back. A fault
 * latches the sound CPU as faulted (GENESIS_DIAG_Z80_NATIVE_DRIVER_FAULT): the replacement then stays silent for the run. There is no fallback. */
typedef struct GenesisZ80NativeReport {
  const char *driver;    /* "gems" */
  const char *version;   /* verified catalog version of the bound image */
  const char *fault;     /* stable fault name, "none" when healthy */
  uint64_t commands, sequences, dac_samples, ticks, missed_ticks;
  uint32_t activations;  /* images bound to the replacement during the run */
} GenesisZ80NativeReport;

struct GenesisZ80Machine;
typedef struct GenesisZ80NativeDriver {
  void *context;
  int (*identify)(void *context, const uint8_t signature[32], const char **version);   /* 1 = verified image */
  void (*start)(void *context, struct GenesisZ80Machine *machine, uint64_t master_ticks);
  void (*suspend)(void *context, uint64_t master_ticks);   /* BUSREQ or /RESET asserted: the Z80 stops (optional, may be NULL) */
  void (*resume)(void *context, uint64_t master_ticks);
  int (*run_to)(void *context, uint64_t master_ticks);                                  /* 0 healthy, else a fault; the driver stays inert */
  void (*report)(const void *context, GenesisZ80NativeReport *out);
  void (*digest)(const void *context, uint8_t out[32]);
  /* Save states (ADR 0291). `state_put` writes the driver's complete canonical state (0 = it does not fit); `state_stage` decodes and validates a payload into PRIVATE storage
   * against the guest clock and the chip's Timer A schedule and returns it (NULL = refused; nothing live is touched); `state_commit` installs staged state and rebinds the live host
   * (it cannot fail and writes to no chip); `state_discard` drops staged state that was not committed. */
  uint32_t (*state_put)(const void *context, uint8_t *out, uint32_t capacity);
  void *(*state_stage)(void *context, const uint8_t *in, uint32_t length, uint64_t master_ticks, uint64_t chip_timer_a_expiry);
  void (*state_commit)(void *context, void *staged);
  void (*state_discard)(void *context, void *staged);
  const char *driver;               /* "gems" */
  uint32_t implementation_version;  /* the replacement's behaviour version (part of the build identity and of a state's identity) */
  uint32_t state_schema;            /* the layout of the payload `state_put` writes */
} GenesisZ80NativeDriver;
#define GENESIS_Z80_NATIVE_STATE_MAX 6144U

typedef struct GenesisZ80Machine {
  Z80Runtime cpu;
  GenesisRuntime *runtime;
  GenesisZ80Hooks hooks;                  /* installed into runtime->z80_hooks by genesis_z80_machine_attach */
  uint32_t bound_ordinal;                 /* the RAM-backed image the Z80 executes (code-image identity); 0 = none */
  uint32_t last_bound;                    /* the image bound by the previous epoch (a restart re-binds it) */
  uint64_t cycle_base_master_ticks;       /* master time at which this Z80 run's cycle counter was 0 */
  GenesisDiagnosticCategory view_stop;    /* 0, or the first typed view stop latched since the last clear */
  /* Sound-CPU fault isolation (contract section 18). Latched once, never cleared for the run: a structural Z80 code mutation
   * (z80_code_mismatch) disables only the Z80; the M68K, VDP, input and the devices continue. 0 = healthy. */
  GenesisDiagnosticCategory sound_fault;
  uint32_t sound_fault_epoch;             /* image epochs seen when the fault latched */
  uint64_t sound_fault_master_ticks;      /* guest master time at the fault (the Z80 clock position) */
  GenesisZ80UnknownImageFunction on_unknown_image;
  void *unknown_image_context;
  const GenesisZ80BankView *bank_view;    /* SEG-114: NULL = the Genesis cartridge/work-RAM view */
  const GenesisZ80NativeDriver *native_driver;  /* ADR 0291: NULL = no native replacement is available to this program */
  uint8_t native_active;                  /* the bound image is served by the replacement (never by compiled Z80 code) */
  uint32_t native_activations;
  const char *native_version;             /* version text of the last bound verified image */
  uint8_t native_signature[32];           /* the activation signature of the image the replacement is bound to (all zero while it is not) */
  /* SEG-114: a build pass records an unknown image (on_unknown_image) and goes on with the Z80 quiesced instead of stopping; the host owns
   * the consequence (it must not let the 68K observe the unexecuted Z80). 0 = the Genesis behaviour (typed stop z80_unknown_image). */
  uint8_t quiesce_unknown_image;
  /* SEG-114: 1 = an unsupported Z80-side access (view stop) isolates the Z80 like a structural mutation (sound muted, the machine continues). 0 = typed stop. */
  uint8_t isolate_view_stops;
  /* SEG-115 (ADR 0259): 1 = a faulted (isolated) sound CPU is re-armed by the next genuine image epoch (a /RESET release that starts a
   * pristine Z80 from RAM that the epoch's signature selects), counted in `sound_recoveries`. The fault describes the *executing* image, not
   * the next one: the reset Z80 runs the registered image from its architectural reset state and the RAM-backed guard is unchanged. 0 = the
   * Genesis behaviour (the fault is permanent for the run, contract section 18). */
  uint8_t rearm_faulted_on_epoch;
  /* ADR 0376: 1 = the narrower Genesis rule. A sound CPU isolated by a structural code mismatch is re-armed by a genuine image epoch only when that
   * epoch uploads a REGISTERED image that has not itself been isolated in this run (`isolated_images`). Every other epoch leaves the CPU isolated:
   * the same image again (a self-modifying driver would only fault again), a plain restart, and an unregistered image (never a stop). */
  uint8_t rearm_on_other_image;
  /* A build pass sets it: an unregistered image uploaded while the CPU is isolated is reported through on_unknown_image and stops the pass like any
   * other, so that the build can register it. 0 = the product behaviour (the CPU stays isolated). */
  uint8_t discover_while_isolated;
  uint16_t isolated_images;              /* bit n-1: image ordinal n was isolated in this run (ordinals 1-16, the image ceiling) */
  uint32_t sound_recoveries;
  uint32_t first_recovered_epoch;        /* image epochs seen at the first fault that a later epoch recovered (0: none); evidence only, not machine state */
  uint64_t first_recovered_master_ticks;

  /* Opt-in aggregate evidence (counts only; never an address or value; SEG-032-T010). */
  uint64_t count_reset_assert, count_reset_release, count_busreq_assert, count_busreq_release, count_bank_writes, count_banked_reads;
  uint64_t count_ym_writes, count_ym_reads, count_psg_writes;  /* SEG-115: accesses ORIGINATING in the Z80 (the 68000's are the device's own counts) */
} GenesisZ80Machine;

/* Non-zero once the sound CPU is faulted (isolated). */
static inline int genesis_z80_machine_sound_faulted(const GenesisZ80Machine *machine) {
  return machine->sound_fault != (GenesisDiagnosticCategory)0;
}

/* Zeroes the machine, installs the host callbacks and puts the Z80 in its architectural reset state. The RAM is the
 * runtime's `devices.z80_bus.z80_ram`; the bank register is `devices.z80_bus.bank`. */
void genesis_z80_machine_init(GenesisZ80Machine *machine, GenesisRuntime *runtime);

/* init + install the runtime hooks: from now on the Z80 follows the M68K clock, BUSREQ/RESET edges act on it and an image
 * epoch activates a compiled image (or stops with z80_unknown_image). */
void genesis_z80_machine_attach(GenesisZ80Machine *machine, GenesisRuntime *runtime);

/* Runs the Z80 to guest time `master_ticks` (the hook the runtime calls). 0 = ok, non-zero = typed stop in *stop. */
int genesis_z80_machine_run_to(GenesisZ80Machine *machine, uint64_t master_ticks, GenesisRuntimeStop *stop);

/* SHA-256 of the architectural Z80 state, the bound image and the time base (determinism evidence; never a snapshot). */
void genesis_z80_machine_state_digest(const GenesisZ80Machine *machine, uint8_t out[32]);

/* The activation signature S1* (contract section 7) of a hold window: SHA-256 over the tag and, for every maximal run of written
 * bytes, u16le offset, u16le length and the bytes. `extent_count` receives the number of runs. */
void genesis_z80_activation_signature(const uint8_t *ram, const uint8_t *written, uint32_t *extent_count, uint8_t out[32]);

/* Master time of the machine's current Z80 cycle counter. */
uint64_t genesis_z80_machine_master_ticks(const GenesisZ80Machine *machine);

#endif
