/* segarecomp_mod.h -- native SDK ABI 2 core (docs/architecture/native-sdk-abi-2.md, ADR 0283).
 *
 * Strict C11 plus <stddef.h> and <stdint.h> only. This is NOT a sandbox: a native provider is trusted code compiled into the program. ABI 1 (platforms/genesis/sdk/segarecomp_genesis_patch.h)
 * is unchanged and coexists; one source exports exactly one entry symbol. A provider includes its platform header (segarecomp_mod_genesis.h, segarecomp_mod_sms.h, segarecomp_mod_scd.h or segarecomp_mod_saturn.h),
 * which includes this file and pins the platform; the host passes -DSEGA_MOD_TARGET_PLATFORM=<id> and -DSEGA_MOD_TARGET_ABI_MAJOR=2, so a provider written for another platform or ABI
 * fails to compile with a stable class name in the message.
 *
 * Evolution (ABI 2 section 8): append-only. New fields go at the end or in `reserved`; new enum values and capability ids only at the end; nothing is removed, reordered or changes meaning.
 */
#ifndef SEGARECOMP_MOD_H
#define SEGARECOMP_MOD_H

#include <stddef.h>
#include <stdint.h>

#define SEGA_MOD_ABI_MAJOR 2U
#define SEGA_MOD_ABI_MINOR 10U /* a host with a larger minor accepts a provider requiring a smaller or equal minor. Minor 1 (ADR 0320, SEG-152-T003): the exact-frame view and VDP helpers of the Genesis table; minor 2 (SEG-152-T007): SegaGenesisRenderApi::scenery_generic_rows; minor 3 (SEG-152-T017): SegaGenesisRenderApi::scenery_row_origin; minor 4 (SEG-145-T008): the audio API (SegaModAudioApi, SegaGenesisFeatures::audio) and the two audio status values; minor 5 (SEG-147-T004/T006): the Master System render API and VDP view (SegaMasterSystemFeatures::render, ::vdp) and the present.transform capability; minor 6 (SEG-145-T013): the audio API on the Master System and Sega CD (SegaMasterSystemFeatures::audio, SegaCdFeatures::audio); minor 7 (SEG-153-T085, ADR 0355): the package's own data assets (SegaGenesisFeatures::asset) and gamepad rumble (SegaGenesisFeatures::rumble, the output.rumble capability); in the same unreleased minor 7 (SEG-147-T013, ADR 0356/0357): the Master System authored widescreen table and exact-frame view (SegaMasterSystemFeatures::widescreen, ::frame) and the z80.rom read space; also in that unreleased minor 7 (SEG-148-T015, ADR 0358): the Genesis VDP render API, exact-frame view and VDP helpers on the Sega CD (SegaCdFeatures::render, ::frame, ::vdp), SegaGenesisRenderApi::view_bound and (SEG-148-T019, ADR 0362) ::scenery_approximate on both tables and the frame.word_ram capability (Sega CD); minor 8 (ADR 0403): the Saturn (segarecomp_mod_saturn.h) and its drawing.read and drawing.edit capabilities; minor 9 (ADR 0419): render.canvas; minor 10 (ADR 0427): render.players; also in that unreleased minor 10 (ADR 0433): SegaSaturnFeatures::disc and the disc.change capability */

#if defined(SEGA_MOD_TARGET_ABI_MAJOR) && (SEGA_MOD_TARGET_ABI_MAJOR != SEGA_MOD_ABI_MAJOR)
#error "E_ABI_HEADER_MISMATCH: the manifest abi.native differs from SEGA_MOD_ABI_MAJOR of this header"
#endif

/* ADR 0320 decision 10: the host passes -DSEGA_MOD_TARGET_ABI_MINOR=<manifest abi.minor> (0 when the manifest declares none). A source targeting a minor this header does not provide fails with a stable class. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR > SEGA_MOD_ABI_MINOR)
#error "E_ABI_MINOR_TOO_NEW: the manifest abi.minor is larger than SEGA_MOD_ABI_MINOR of this header"
#endif

/* Preprocessor-visible platform ids (an enum constant cannot be tested by #if); equal to SegaModPlatform. */
#define SEGA_MOD_PLATFORM_ID_GENESIS 1
#define SEGA_MOD_PLATFORM_ID_MASTER_SYSTEM 2
#define SEGA_MOD_PLATFORM_ID_SEGA_CD 3
#define SEGA_MOD_PLATFORM_ID_SATURN 4

typedef enum SegaModPlatform {
  SEGA_MOD_PLATFORM_GENESIS = 1,
  SEGA_MOD_PLATFORM_MASTER_SYSTEM = 2,
  SEGA_MOD_PLATFORM_SEGA_CD = 3,
  SEGA_MOD_PLATFORM_SATURN = 4 /* minor 8 (ADR 0403) */
} SegaModPlatform;

typedef enum SegaModPhase {
  SEGA_MOD_PHASE_RESET = 1,
  SEGA_MOD_PHASE_FRAME_BEGIN,
  SEGA_MOD_PHASE_INPUT,
  SEGA_MOD_PHASE_POST_INPUT,
  SEGA_MOD_PHASE_HOOK_ENTRY,
  SEGA_MOD_PHASE_HOOK_EXIT,
  SEGA_MOD_PHASE_FRAME_END,
  SEGA_MOD_PHASE_RENDER
} SegaModPhase;

typedef enum SegaModStatus {
  SEGA_MOD_OK = 0,
  SEGA_MOD_E_CAPABILITY = 1,
  SEGA_MOD_E_SPACE = 2,
  SEGA_MOD_E_RANGE = 3,
  SEGA_MOD_E_ALIGNMENT = 4,
  SEGA_MOD_E_READONLY = 5,
  SEGA_MOD_E_NOT_OWNER = 6,
  SEGA_MOD_E_BUDGET = 7,
  SEGA_MOD_E_PHASE = 8,
  SEGA_MOD_E_AUDIO_TARGET = 9, /* minor 4: the call has no verified interface: the manifest declares no mapping for it */
  SEGA_MOD_E_AUDIO_NAME = 10,  /* minor 4: the name is not one of the declared mapping's values */
  SEGA_MOD_E_ASSET_UNDECLARED = 11, /* minor 7: the package declares no data asset with this payload path */
  SEGA_MOD_E_ASSET_MISSING = 12,    /* minor 7: the declared asset's installed resource file is absent or unreadable */
  SEGA_MOD_E_ASSET_CORRUPT = 13     /* minor 7: the installed resource does not match the approved package (size or SHA-256) */
} SegaModStatus;

/* Capability ids (ABI 2 section 4; append-only; 0 and unlisted ids are reserved). `granted` is a bitset indexed by id. */
enum {
  SEGA_MOD_CAP_HOST_LOG = 1,
  SEGA_MOD_CAP_FRAME_WORK_RAM = 2,
  SEGA_MOD_CAP_FRAME_VDP = 3,
  SEGA_MOD_CAP_FRAME_SMS_VDP = 4,
  SEGA_MOD_CAP_SCENERY_WORDS = 5,
  SEGA_MOD_CAP_OVERLAY_RGBA = 6,
  SEGA_MOD_CAP_MEMORY_READ = 7,
  SEGA_MOD_CAP_MEMORY_WRITE = 8,
  SEGA_MOD_CAP_INPUT_READ = 9,
  SEGA_MOD_CAP_INPUT_INTERCEPT = 10,
  SEGA_MOD_CAP_HOOK_FUNCTION = 11,
  SEGA_MOD_CAP_STATE_MOD = 12,
  SEGA_MOD_CAP_AUDIO_EVENT_READ = 13,
  SEGA_MOD_CAP_AUDIO_COMMAND_SEND = 14,
  SEGA_MOD_CAP_AUDIO_HOST_PLAY = 15,
  SEGA_MOD_CAP_PRESENT_TRANSFORM = 16, /* minor 5: presentation-only palette mapping and picture offset */
  SEGA_MOD_CAP_OUTPUT_RUMBLE = 17,     /* minor 7: gamepad rumble requests (presentation-only output, never guest state) */
  SEGA_MOD_CAP_FRAME_WORD_RAM = 18,    /* minor 7 (SEG-148-T015): Sega CD `render` reads of the declared main Word RAM ranges from a frame-coherent host copy (segarecomp_mod_scd.h) */
  SEGA_MOD_CAP_DRAWING_READ = 19,      /* minor 8 (ADR 0403): the Saturn drawing list of the picture, in `render` */
  SEGA_MOD_CAP_DRAWING_EDIT = 20,      /* minor 8 (ADR 0403): changes to how that list is shown (presentation only) */
  SEGA_MOD_CAP_FRAME_SUB_RAM = 21,     /* minor 8 (ADR 0405): Sega CD `render` reads of the declared sub-CPU memory ranges from a frame-coherent host copy (segarecomp_mod_scd.h) */
  SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM = 22, /* minor 8 (ADR 0406): Sega CD: writes, and live reads, of the declared sub.prg_ram ranges */
  SEGA_MOD_CAP_RENDER_CANVAS = 23,     /* minor 9 (ADR 0419): a picture of the mod's own, drawn on the graphics processor (segarecomp_mod_canvas.h) */
  SEGA_MOD_CAP_RENDER_PLAYERS = 24,    /* minor 10 (ADR 0427): a picture for each of two players (segarecomp_mod_players.h) */
  SEGA_MOD_CAP_DISC_CHANGE = 25        /* minor 10 (ADR 0433): the Saturn's disc drive: which disc of the game is in it, and another one in its place */
};

/* SEG-145-T008 (ABI minor 4, docs/architecture/modding-audio-architecture.md section 10): the cross-platform audio API. It knows no sound chip, driver or id: every call resolves a NAME through a mapping the
 * package declared and verified (`mappings`, in the platform's writable work RAM: m68k.work_ram, z80.work_ram or main.work_ram), or fails. A command writes the declared value into the declared work-RAM mailbox as an ordinary staged write (phases section 4): it is committed with the
 * callback, takes no guest time, counts against the write budget and enters the replay witness; the mailbox holds one value (the SDK never queues, retries or acknowledges). Channels:
 *   play_sfx(name)    a value `name` of the command mapping with id "sfx"        (audio.command.send)
 *   play_music(name)  a value `name` of the command mapping with id "music"      (audio.command.send)
 *   stop_music()      the value named "stop" of the command mapping "music"      (audio.command.send)
 *   read_event(mapping, out)  the first declared event name of the event mapping `mapping` whose value the observed location holds now, else "" (audio.event.read; a level, not a queue)
 * Command phases: frame-begin, post-input, hook-entry, hook-exit, frame-end. Event phases: frame-end, render. There is no volume call: no mapping or platform exposes a verified control.
 * Each call returns a SegaModStatus; a non-zero result is also a fault of the callback (SEGA_MOD_E_CAPABILITY, _PHASE, _AUDIO_TARGET, _AUDIO_NAME, _RANGE for a NULL argument, _BUDGET). */
#define SEGA_MOD_AUDIO_NAME_BYTES 33U /* the longest mapping or value name (32) and its terminator */
typedef struct SegaModAudioApi {
  uint32_t size; /* the host's sizeof */
  int (*play_sfx)(const char *name);
  int (*play_music)(const char *name);
  int (*stop_music)(void);
  int (*read_event)(const char *mapping, char name_out[SEGA_MOD_AUDIO_NAME_BYTES]);
  void *reserved[4]; /* NULL */
} SegaModAudioApi;

/* Host services. The host fills it; `size` is the host's sizeof; a provider reads only fields below `size`. Every pointer may be NULL when its capability was not granted. */
typedef struct SegaModHost {
  uint32_t size, abi_major, abi_minor, platform; /* platform: SegaModPlatform */
  uint64_t granted[2];                           /* required capabilities are always set, optional ones only if granted */
  const void *platform_features;                 /* the typed per-platform table of the platform header; never NULL for a supported platform */
  uint32_t platform_features_size;
  uint32_t phase;                                /* SegaModPhase of the current callback */
  uint64_t frame;                                /* guest frame counter, deterministic */
  void (*log)(const char *ascii, uint32_t len);  /* host.log: <= 256 bytes per line, <= 16 lines per callback */
  /* `width` is in BYTES (1, 2 or 4), values are in the guest's byte order semantics (big-endian on Genesis); `port` is 1 or 2; `buttons` are the platform's pad bits. Every call is checked against the
   * capability granted, the current phase, the declared range and alignment; a violation returns a SegaModStatus AND faults the callback (docs/architecture/mod-execution-phases.md section 6). */
  int (*read)(uint32_t space, uint32_t offset, uint32_t width, uint32_t *value);
  int (*write)(uint32_t space, uint32_t offset, uint32_t width, uint32_t value);
  int (*input_get)(uint32_t port, uint32_t *buttons);
  int (*input_set)(uint32_t port, uint32_t buttons);
  uint32_t reserved[16]; /* zero; future append-only fields follow */
} SegaModHost;

typedef struct SegaModProvider {
  uint32_t size, abi_major, required_minor, platform;
  const char *name;
  uint32_t implementation_version;
  int (*init)(void *state, const SegaModHost *host);
  void (*phase)(void *state, const SegaModHost *host);
  int (*hook)(void *state, const SegaModHost *host, uint32_t hook_id);
  int (*save_state)(void *state, uint8_t *out, uint32_t cap, uint32_t *len);
  int (*load_state)(void *state, const uint8_t *in, uint32_t len);
  void *reserved[8]; /* NULL */
} SegaModProvider;

/* The ABI 2 entry symbol (ABI 1 uses segarecomp_patch_provider). */
const SegaModProvider *segarecomp_mod_provider(void **state_out);

/* Load-time negotiation (ABI 2 section 5, classes in the table below). The manifest's required capability set arrives as `required` (bitset by id). */
typedef enum SegaModNegotiation {
  SEGA_MOD_NEG_OK = 0,
  SEGA_MOD_NEG_E_ABI_UNSUPPORTED,
  SEGA_MOD_NEG_E_ABI_PLATFORM,
  SEGA_MOD_NEG_E_ABI_MINOR_TOO_NEW,
  SEGA_MOD_NEG_E_ABI_TABLE_SIZE,
  SEGA_MOD_NEG_E_ABI_ENTRY_MISSING,
  SEGA_MOD_NEG_E_CAPABILITY_UNSUPPORTED
} SegaModNegotiation;

static inline int sega_mod_is_granted(const SegaModHost *host, unsigned id) {
  return id < 128U && ((host->granted[id / 64U] >> (id % 64U)) & 1U) != 0U;
}

static inline SegaModNegotiation sega_mod_negotiate(const SegaModProvider *provider, const SegaModHost *host, const uint64_t required[2]) {
  unsigned i;
  if (provider == NULL) return SEGA_MOD_NEG_E_ABI_ENTRY_MISSING;
  if (provider->abi_major != SEGA_MOD_ABI_MAJOR || host->abi_major != SEGA_MOD_ABI_MAJOR) return SEGA_MOD_NEG_E_ABI_UNSUPPORTED;
  if (provider->platform != host->platform) return SEGA_MOD_NEG_E_ABI_PLATFORM;
  if (provider->required_minor > host->abi_minor) return SEGA_MOD_NEG_E_ABI_MINOR_TOO_NEW;
  if (provider->size < sizeof(SegaModProvider) || (provider->size % sizeof(void *)) != 0U) return SEGA_MOD_NEG_E_ABI_TABLE_SIZE;
  for (i = 0; i < 128U; ++i)
    if (((required[i / 64U] >> (i % 64U)) & 1U) != 0U && !sega_mod_is_granted(host, i)) return SEGA_MOD_NEG_E_CAPABILITY_UNSUPPORTED; /* a required capability is never silently dropped */
  return SEGA_MOD_NEG_OK;
}

/* The stable diagnostic class of a negotiation result ("" for SEGA_MOD_NEG_OK). */
static inline const char *sega_mod_negotiation_class(SegaModNegotiation n) {
  switch (n) {
    case SEGA_MOD_NEG_E_ABI_UNSUPPORTED: return "E_ABI_UNSUPPORTED";
    case SEGA_MOD_NEG_E_ABI_PLATFORM: return "E_ABI_PLATFORM";
    case SEGA_MOD_NEG_E_ABI_MINOR_TOO_NEW: return "E_ABI_MINOR_TOO_NEW";
    case SEGA_MOD_NEG_E_ABI_TABLE_SIZE: return "E_ABI_TABLE_SIZE";
    case SEGA_MOD_NEG_E_ABI_ENTRY_MISSING: return "E_ABI_ENTRY_MISSING";
    case SEGA_MOD_NEG_E_CAPABILITY_UNSUPPORTED: return "E_CAPABILITY_UNSUPPORTED";
    case SEGA_MOD_NEG_OK: break;
  }
  return "";
}

#endif /* SEGARECOMP_MOD_H */
