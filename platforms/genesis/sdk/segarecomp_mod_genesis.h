/* segarecomp_mod_genesis.h -- ABI 2 Genesis feature table (docs/architecture/native-sdk-abi-2.md section 3). ABI 1's segarecomp_genesis_patch.h is separate and unchanged. */
#ifndef SEGARECOMP_MOD_GENESIS_H
#define SEGARECOMP_MOD_GENESIS_H

#include <segarecomp_mod.h>

#include <segarecomp_mod_canvas.h>
#include <segarecomp_mod_players.h>

#include "segarecomp_mod_genesis_vdp.h" /* SEG-148-T015: the render API, exact-frame view and VDP helpers (shared with the Sega CD table: the same VDP); it includes segarecomp_genesis_vsprite.h */

#define SEGA_MOD_PLATFORM SEGA_MOD_PLATFORM_GENESIS
#if defined(SEGA_MOD_TARGET_PLATFORM) && (SEGA_MOD_TARGET_PLATFORM != SEGA_MOD_PLATFORM_ID_GENESIS)
#error "E_ABI_PLATFORM: this provider includes the Genesis header but the target platform is different"
#endif

/* Space identifiers are named constants of this table (never a numeric literal shared across platforms); append-only. */
typedef enum SegaGenesisSpace {
  SEGA_GEN_SPACE_M68K_WORK_RAM = 1, /* the only mod-writable Genesis space */
  SEGA_GEN_SPACE_M68K_ROM,          /* read at build time only */
  SEGA_GEN_SPACE_Z80_RAM,           /* limited read */
  SEGA_GEN_SPACE_VDP_VRAM,
  SEGA_GEN_SPACE_VDP_CRAM,
  SEGA_GEN_SPACE_VDP_VSRAM,
  SEGA_GEN_SPACE_M68K_HOOK_REGS /* the register view of the function hook in flight: offset = slot (0..7 D0-D7, 8..15 A0-A7, 16 CCR, 17 cycle counter, 24..31 stack slot 0..7), width 4; mod-execution-phases.md 5.3 */
} SegaGenesisSpace;

typedef struct SegaGenesisFeatures {
  uint32_t size; /* the host's sizeof */
  uint32_t work_ram_bytes, vram_bytes, vdp_registers, cram_bytes, vsram_bytes, visible_lines; /* 65536, 65536, 24, 128, 80, 224 */
  uint32_t reserved[8];
  /* Appended by SEG-138-T011 (append-only: a provider reads this field only when `size` covers it). Non-NULL exactly when overlay.rgba was granted. */
  const SegaGenesisRenderApi *render;
  /* Appended by SEG-152-T003/T004 (ABI minor 1; a provider reads these only when `size` covers them and its manifest declares abi.minor >= 1). */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 1)
  /* ADR 0320 decision 10: a source whose manifest declares no abi.minor (0) does not see the minor-1 members; using one fails to compile ("no member named frame/vdp": declare "abi": {"native": 2, "minor": 1}). */
  const void *e_abi_minor_1_required_frame;
  const void *e_abi_minor_1_required_vdp;
#else
  const SegaGenesisFrameView *frame;   /* non-NULL only inside the exact-frame render callback of a provider granted frame.vdp */
  const SegaGenesisVdpHelpers *vdp;    /* non-NULL exactly when frame.vdp was granted */
#endif
  /* Appended by SEG-145-T008 (ABI minor 4; declare abi.minor = 4 and required_minor = 4, and read it only when `size` covers it). Non-NULL exactly when audio.command.send or audio.event.read was granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 4)
  const void *e_abi_minor_4_required_audio;
#else
  const SegaModAudioApi *audio;
#endif
  /* Appended by SEG-153-T085 (ABI minor 7, ADR 0355; declare abi.minor = 7 and required_minor = 7, and read them only when `size` covers them). */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 7)
  const void *e_abi_minor_7_required_asset;
  const void *e_abi_minor_7_required_rumble;
#else
  /* The package's OWN declared `asset` payloads of class `data` (opaque blobs: art, tables). They are installed beside the program as separate resource files (never compiled into it) and loaded
   * on the FIRST request for that path: the bytes are read once, checked against the size and SHA-256 of the approved package, and kept until the session ends (the pointer stays valid and the
   * bytes never change; later requests do not touch the disk). Returns SEGA_MOD_OK, SEGA_MOD_E_RANGE (NULL arguments), SEGA_MOD_E_ASSET_UNDECLARED (no such payload path in this package),
   * SEGA_MOD_E_ASSET_MISSING, SEGA_MOD_E_ASSET_CORRUPT or SEGA_MOD_E_BUDGET (the program's loaded-asset bound); a failure is remembered for the session, is never a fault and is reported once by
   * the host. Only this package's declared paths resolve: the path is a lookup key, never a file name. Any phase, no capability. NULL when the package declares no data asset. */
  int (*asset)(const char *path, const uint8_t **data, uint32_t *size);
  /* output.rumble: requests a rumble of the gamepad of `port` (1 or 2): `low` / `high` are the low- and high-frequency motor strengths (0..65535), `duration_ms` 0..2000 (0 stops). Staged and
   * committed with the callback (the latest request per port wins); the host drives the player's gamepad only when the player enabled rumble and the pad supports it, and never feeds anything back:
   * it is presentation-only output, not guest state, not saved, and a request is not an error when nothing rumbles. Out-of-range arguments are a range fault. NULL unless output.rumble was granted. */
  int (*rumble)(uint32_t port, uint32_t low, uint32_t high, uint32_t duration_ms);
#endif
  /* Appended by ADR 0419 (ABI minor 9; declare abi.minor = 9 and required_minor = 9, and read it only when `size` covers it): the hardware canvas. NULL unless render.canvas was granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 9)
  const void *e_abi_minor_9_required_canvas;
#else
  const SegaModCanvasApi *canvas;
#endif
  /* Appended by ADR 0427 (ABI minor 10; declare abi.minor = 10 and required_minor = 10, and read it only when `size` covers it): a picture for each player. NULL unless render.players was granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 10)
  const void *e_abi_minor_10_required_players;
#else
  const SegaModPlayersApi *players;
#endif
} SegaGenesisFeatures;

#endif /* SEGARECOMP_MOD_GENESIS_H */
