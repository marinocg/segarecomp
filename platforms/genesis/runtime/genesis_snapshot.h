/*
 * SEG-131 (ADR 0278, docs/architecture/genesis-save-states-persistence-and-rewind.md): reversible Genesis machine snapshots.
 *
 * A snapshot is a versioned, canonical, little-endian "SGSTATE" container holding every execution-affecting mutable component of the
 * initialized machine: the MC68000 registers, work RAM, the VDP (including a DMA in progress), the Z80 bus and its RAM, the controller
 * latches, interrupt and raster scheduling, cartridge SRAM/EEPROM bytes and EEPROM protocol state, the Z80 CPU and, in a sound build, the
 * PSG, the YM2612 and the deterministic mixer. Host pointers, callbacks, immutable ROM references, SDL objects and diagnostic observers are
 * never serialized: they stay attached to the machine that is being restored.
 *
 * Capture is `const` and may happen only at the documented barrier (between two `genesis_runtime_run` slices). Restore is two-phase: the
 * whole container is parsed, bounded and validated into temporary storage first (nothing of the running machine is touched), and only then
 * committed with plain copies that cannot fail. Any failure leaves the machine byte-identical.
 *
 * Plain C11. A sound-disabled program passes NULL for `z80` and `audio` (and is then bound to sound-less states); define
 * SEGARECOMP_GENESIS_SOUND when compiling the module for a sound-carrying program.
 */
#ifndef SEGARECOMP_GENESIS_SNAPSHOT_H
#define SEGARECOMP_GENESIS_SNAPSHOT_H

#include <stddef.h>
#include <stdint.h>

#include "runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

struct GenesisZ80Machine;
struct GenesisAudio;

#define GENESIS_SNAPSHOT_MAGIC "SGSTATE"            /* 7 characters + NUL = 8 bytes */
#define GENESIS_SNAPSHOT_CONTAINER_VERSION 1U
#define GENESIS_SNAPSHOT_STATE_SCHEMA 1U
#define GENESIS_SNAPSHOT_MAX_FILE_BYTES (4U * 1024U * 1024U)
#define GENESIS_SNAPSHOT_MAX_THUMB_W 352U
#define GENESIS_SNAPSHOT_MAX_THUMB_H 256U

/* machine_flags */
#define GENESIS_SNAPSHOT_FLAG_SOUND 0x0001U
#define GENESIS_SNAPSHOT_FLAG_SRAM 0x0002U
#define GENESIS_SNAPSHOT_FLAG_EEPROM 0x0004U
#define GENESIS_SNAPSHOT_FLAG_MOD 0x0010U            /* SEG-138-T006 (ADR 0299): the machine carries a mod (GenesisSnapshotModState): the state has a MODSTATE section and is bound to that mod's identity */
#define GENESIS_SNAPSHOT_FLAG_NATIVE_SOUND 0x0008U   /* the program carries a native sound-driver replacement (ADR 0291): its states are bound to that backend and cannot cross to a program without it */

typedef enum GenesisSnapshotStatus {
  GENESIS_SNAPSHOT_OK = 0,
  GENESIS_SNAPSHOT_BAD_ARGUMENT,
  GENESIS_SNAPSHOT_NO_MEMORY,
  GENESIS_SNAPSHOT_TOO_LARGE,         /* the file exceeds GENESIS_SNAPSHOT_MAX_FILE_BYTES */
  GENESIS_SNAPSHOT_TRUNCATED,         /* shorter than the structure it declares */
  GENESIS_SNAPSHOT_BAD_MAGIC,
  GENESIS_SNAPSHOT_UNSUPPORTED_VERSION,
  GENESIS_SNAPSHOT_BAD_LAYOUT,        /* section table / lengths / offsets / trailing bytes */
  GENESIS_SNAPSHOT_UNKNOWN_SECTION,   /* an unknown or duplicated section, or a required one missing */
  GENESIS_SNAPSHOT_INTEGRITY,         /* the SHA-256 does not match the content */
  GENESIS_SNAPSHOT_WRONG_CARTRIDGE,   /* source or variant identity differs from the running machine's */
  GENESIS_SNAPSHOT_INCOMPATIBLE,      /* region, machine profile (sound/SRAM/EEPROM) or execution fingerprint differs */
  GENESIS_SNAPSHOT_INVALID_STATE,     /* a value is outside what the device can hold */
  GENESIS_SNAPSHOT_IMAGE_MISSING,     /* a Z80 image the state executes is not in this program's registry */
  GENESIS_SNAPSHOT_NOT_CAPTURABLE,    /* the machine is in a latched stop (Z80 view stop, mixer fault, ...): never snapshot it */
  GENESIS_SNAPSHOT_MOD_MISMATCH,      /* E_STATE_MOD_MISMATCH: the state was written with another mod set/version/schema (or with none, or this build has none) */
  GENESIS_SNAPSHOT_MOD_UNAVAILABLE,   /* E_STATE_UNAVAILABLE: a guest-affecting mod without `state.mod` (or whose state cannot be saved): no state is ever produced */
  GENESIS_SNAPSHOT_MOD_REJECTED,      /* E_STATE_MOD_REJECTED: the mod refused its own saved state (malformed blob, failing load); the machine's guest state is unchanged */
  GENESIS_SNAPSHOT_OLDER_VERSION      /* genesis_snapshot_adopt: a state of an older version of this mod that does not fit this version */
} GenesisSnapshotStatus;

/* A short, user-presentable reason for a status. Never NULL. */
const char *genesis_snapshot_status_text(GenesisSnapshotStatus status);

/* SEG-138-T006 (ADR 0299): the seam through which a mod's own state joins the container (`MODSTATE` section). The snapshot module never links a scheduler: the mod scheduler
 * (mod_scheduler.h, genesis_mod_snapshot_state) fills this table. The section holds { payload version, `identity`, `state_schema`, an opaque body }; the body is produced and
 * understood only by the codec, bounded by GENESIS_SNAPSHOT_MOD_BODY_MAX. */
#define GENESIS_SNAPSHOT_MOD_BLOB_MAX 65536U                       /* the mod's own state (phases section 6.2) */
#define GENESIS_SNAPSHOT_MOD_BODY_MAX (GENESIS_SNAPSHOT_MOD_BLOB_MAX + 2048U)
typedef struct GenesisSnapshotModState {
  void *ctx;
  uint8_t identity[32];     /* the mod's package identity (an exact match is required to restore) */
  uint32_t state_schema;    /* the mod's declared state schema (an exact match is required) */
  uint8_t compat[32];       /* digest of everything else that decides whether a state is usable (ABI major, granted capability sets, registered phases, hook bindings): folded into the execution fingerprint */
  /* Writes the body into out[0..cap). Returns its length, or a value greater than `cap` on failure (`*status` then says why: MOD_UNAVAILABLE or NOT_CAPTURABLE). Does not modify the mod. */
  uint32_t (*put)(void *ctx, uint8_t *out, uint32_t cap, GenesisSnapshotStatus *status);
  /* Validates a body into private staged storage; nothing the mod or the machine owns is touched. NULL = invalid (malformed, out-of-range value). */
  void *(*stage)(void *ctx, const uint8_t *body, uint32_t length);
  /* The only step that can still fail: hands the mod its blob. Called before any guest state is replaced; on failure the mod is back to (or disabled from) its previous state and
   * the guest state is untouched. Returns 0 on success. */
  int (*apply)(void *ctx, void *staged);
  /* Cannot fail: installs the scheduler-side state into the (already restored) machine. Consumes `staged`. */
  void (*commit)(void *ctx, void *staged, GenesisRuntime *runtime);
  /* Drops `staged` without effect. */
  void (*discard)(void *ctx, void *staged);
  /* Whether a body written under another `compat` (an older version of the mod) means the same here: nothing in it refers to the hook table. NULL = never. */
  int (*portable)(void *ctx, const uint8_t *body, uint32_t length);
} GenesisSnapshotModState;

/* The parts of one initialized machine. `z80` and `audio` are both NULL (no sound) or both set. */
typedef struct GenesisSnapshotMachine {
  GenesisRuntime *runtime;
  struct GenesisZ80Machine *z80;
  struct GenesisAudio *audio;
  const GenesisSnapshotModState *mod;   /* NULL = no mod (the container is byte-for-byte what it was before SEG-138-T006) */
} GenesisSnapshotMachine;

/* Who the state belongs to: the digest of the image the program was built from (the effective, possibly patched, image) and the variant
 * identity (the patch package; all zero = vanilla). Both are supplied by the host from its trusted launch identity; neither is derived from
 * a title. */
typedef struct GenesisSnapshotIdentity {
  uint8_t source_sha256[32];
  uint8_t variant_sha256[32];
} GenesisSnapshotIdentity;

/* A source-pixel thumbnail (nearest-neighbour reduced by the caller), RGB565 little-endian, row-major, at most 352x256 (ADR 0394). NULL/0 = none. */
typedef struct GenesisSnapshotThumbnail {
  uint16_t width, height;
  const uint8_t *rgb565;
} GenesisSnapshotThumbnail;

/* An owned, exactly-sized container. */
typedef struct GenesisSnapshotBuffer {
  uint8_t *data;
  uint32_t size;
} GenesisSnapshotBuffer;
void genesis_snapshot_buffer_free(GenesisSnapshotBuffer *buffer);

/* The header of a structurally valid, integrity-checked container (pointers refer into the inspected bytes). */
typedef struct GenesisSnapshotInfo {
  uint16_t container_version, state_schema, machine_flags;
  uint32_t region_profile;
  uint8_t source_sha256[32], variant_sha256[32], exec_fingerprint[32];
  uint64_t guest_frame;
  uint64_t guest_master_ticks;
  uint16_t thumb_width, thumb_height;
  const uint8_t *thumb_rgb565;  /* thumb_width * thumb_height * 2 bytes, or NULL */
  uint32_t size;
} GenesisSnapshotInfo;

/* Machine profile flags for a machine (sound / SRAM / EEPROM). */
uint16_t genesis_snapshot_machine_flags(const GenesisSnapshotMachine *machine);

/* Builds a snapshot of the machine at the barrier. Does not modify the machine. */
GenesisSnapshotStatus genesis_snapshot_capture(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity,
                                               const GenesisSnapshotThumbnail *thumbnail, GenesisSnapshotBuffer *out);

/* ADR 0417: the same snapshot in two steps, for a history that stays in memory and is mostly never read again: hashing a snapshot costs more than taking it. `capture_unsealed` leaves the
 * digest zero (nothing accepts the bytes then), `inspect_unsealed` reads the header of such a buffer, and `seal` writes the digest: the result is what genesis_snapshot_capture returns. */
GenesisSnapshotStatus genesis_snapshot_capture_unsealed(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity,
                                                        const GenesisSnapshotThumbnail *thumbnail, GenesisSnapshotBuffer *out);
GenesisSnapshotStatus genesis_snapshot_inspect_unsealed(const uint8_t *data, size_t size, GenesisSnapshotInfo *info);
void genesis_snapshot_seal(GenesisSnapshotBuffer *buffer);

/* Validates the container structure, bounds and SHA-256 and reports its header. Needs no machine; used to list slots and history. */
GenesisSnapshotStatus genesis_snapshot_inspect(const uint8_t *data, size_t size, GenesisSnapshotInfo *info);

/* Everything restore checks before it stages anything (structure, integrity, identity, region, machine profile, execution fingerprint). `info` may be NULL.
 * GENESIS_SNAPSHOT_OK means "restore would be attempted"; the device-level validation still happens in restore itself. */
GenesisSnapshotStatus genesis_snapshot_validate(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity, const uint8_t *data, size_t size,
                                                GenesisSnapshotInfo *info);

/* Restores a snapshot. On any status other than GENESIS_SNAPSHOT_OK the machine is byte-identical to before the call. */
GenesisSnapshotStatus genesis_snapshot_restore(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity,
                                               const uint8_t *data, size_t size);

/* ADR 0420: the same from a buffer of genesis_snapshot_capture_unsealed that never left this process (rollback restores several of them in a second, and hashing one costs more than
 * the rest of the restore). Every other check still runs. Never for bytes from a file or from the network: those are sealed, and genesis_snapshot_restore wants the digest. */
GenesisSnapshotStatus genesis_snapshot_restore_unsealed(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity, const uint8_t *data, size_t size);

/* A state carried over from an older version of the same mod (ADR 0414). `from` names the versions the save folder was carried from (package identities, `carried-from` in the
 * states folder). When the state belongs to one of them and still fits this program, `out` receives a copy that belongs to this version; the file's bytes are never changed.
 * The machine profile, the region and the mod's declared state schema must be the same, and the mod's scheduler state must not refer to the older version's hooks.
 * OK with `out->data` NULL: the state is not from one of them, use it as it is. Another status: it is, but it cannot be used here. The caller still validates the copy. */
GenesisSnapshotStatus genesis_snapshot_adopt(const GenesisSnapshotMachine *machine, const GenesisSnapshotIdentity *identity, const uint8_t (*from)[32], size_t from_count,
                                             const uint8_t *data, size_t size, GenesisSnapshotBuffer *out);

/* ---- SEG-132 (ADR 0279): the section codecs another machine that embeds the Genesis devices reuses -----------------------------------------------------
 * The Sega CD main side is the Genesis VDP, I/O latches, Z80 bus, Z80 machine, YM2612, PSG and mixer behind a different 68000 bus. Its own container (scd_snapshot.c) calls these
 * wrappers for exactly the sections the Genesis codec already proved; nothing here changes what a Genesis snapshot contains. `*_put` writes into `out` (at most `cap` bytes) and returns
 * the byte count (0 = does not fit / not capturable); `*_get` decodes into a STAGED copy only and returns 1 when every value is valid. */
#define GENESIS_SNAPSHOT_PART_VDP_MAX 70000U
#define GENESIS_SNAPSHOT_PART_IO_MAX 70000U
uint32_t genesis_snapshot_part_vdp_put(const GenesisRuntime *runtime, uint8_t *out, uint32_t cap);
int genesis_snapshot_part_vdp_get(GenesisRuntime *stage, const uint8_t *in, uint32_t length);
uint32_t genesis_snapshot_part_io_put(const GenesisRuntime *runtime, uint8_t *out, uint32_t cap);
int genesis_snapshot_part_io_get(GenesisRuntime *stage, const uint8_t *in, uint32_t length);
#ifdef SEGARECOMP_GENESIS_SOUND
#define GENESIS_SNAPSHOT_PART_Z80_MAX 512U
#define GENESIS_SNAPSHOT_PART_PSG_MAX 64U
#define GENESIS_SNAPSHOT_PART_MIXER_MAX 16384U
#define GENESIS_SNAPSHOT_PART_AUDIO_MAX 256U
/* The Z80 machine (`status` receives the Genesis status on failure), PSG chip, YM2612 (via ym2612_save/check/load by the caller), mixer and audio counters. */
uint32_t genesis_snapshot_part_z80_put(const struct GenesisZ80Machine *machine, uint8_t *out, uint32_t cap, GenesisSnapshotStatus *status);
GenesisSnapshotStatus genesis_snapshot_part_z80_get(struct GenesisZ80Machine *stage, const uint8_t *in, uint32_t length);
uint32_t genesis_snapshot_part_psg_put(const struct GenesisAudio *audio, uint8_t *out, uint32_t cap);
int genesis_snapshot_part_psg_get(struct GenesisAudio *stage, const uint8_t *in, uint32_t length);
uint32_t genesis_snapshot_part_mixer_put(const struct GenesisAudio *audio, uint8_t *out, uint32_t cap, GenesisSnapshotStatus *status);
int genesis_snapshot_part_mixer_get(struct GenesisAudio *stage, const uint8_t *in, uint32_t length);
uint32_t genesis_snapshot_part_audio_put(const struct GenesisAudio *audio, uint8_t *out, uint32_t cap);
int genesis_snapshot_part_audio_get(struct GenesisAudio *stage, const uint8_t *in, uint32_t length);
#endif

#ifdef __cplusplus
}
#endif
#endif
