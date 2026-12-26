/* segarecomp_mod_scd.h -- ABI 2 Sega CD feature table (docs/architecture/native-sdk-abi-2.md section 3; ADR 0329, ADR 0358). EXPERIMENTAL.
 *
 * Phases reset, frame-begin, input, post-input, frame-end and render run on the main processor's timeline at the vertical-blank onset: both processors are stopped between instructions, strictly before the
 * onset and its input sample, and a callback takes no guest time. Order at an onset: frame-end(N), render(N), frame-begin(N+1), [the input of frame N+1 is applied], input(N+1), post-input(N+1). There are no
 * function hooks.
 *
 * Guest memory: `host->read` / `host->write` with a SegaCdSpace, width 1, 2 or 4 BYTES, BIG-ENDIAN, 2 and 4 byte accesses even-aligned, inside a manifest-declared range. The space is always named. Main work RAM is
 * writable, and with memory.write.sub.prg_ram (minor 8, ADR 0406) the declared sub PRG RAM ranges: those are written AND read directly at a stopped boundary, whoever holds the sub bus. A space the main processor does not own at that boundary is refused with SEGA_MOD_E_NOT_OWNER (a fault); nothing is ever read through another owner, and a read never
 * synchronises or perturbs a device. In `render` the reads are copies taken after frame-end, never live memory: main work RAM (capability frame.work_ram) and, with frame.word_ram (minor 7, ADR 0358), the
 * main Word RAM ranges the manifest declares for reading (`[[memory]] space = "main.word_ram"`, at most 65536 bytes in all; a larger or empty declaration is refused at build and attach). The Word RAM copy
 * is taken at the same onset and point as the work-RAM copy and holds ONLY the bytes the main processor owned then (2M: owned while main holds Word RAM; 1M: main's bank). A `render` read of a byte that
 * main did not own at that point, or of a frame without a copy (after a restore, before the next onset), returns SEGA_MOD_E_NOT_OWNER and is NOT a fault there (the provider declines what it cannot
 * draw); every other violation of that read (capability, range, alignment) is a fault as everywhere. Outside `render` main Word RAM keeps the live, owner-checked rule above.
 *
 * Input: `host->input_get` / `host->input_set`, ports 1 and 2, the eight pad bits SEGA_SCD_BUTTON_*.
 *
 * Presentation (minor 7, SEG-148-T015): SegaCdFeatures::render / ::frame / ::vdp, the Genesis VDP types of segarecomp_mod_genesis_vdp.h. */
#ifndef SEGARECOMP_MOD_SCD_H
#define SEGARECOMP_MOD_SCD_H

#include <segarecomp_mod.h>

#include "segarecomp_mod_genesis_vdp.h" /* SEG-148-T015: the Sega CD's video is the Genesis VDP: the SAME render API, exact-frame view and VDP helpers as the Genesis table (no Genesis memory space) */

#define SEGA_MOD_PLATFORM SEGA_MOD_PLATFORM_SEGA_CD
#if defined(SEGA_MOD_TARGET_PLATFORM) && (SEGA_MOD_TARGET_PLATFORM != SEGA_MOD_PLATFORM_ID_SEGA_CD)
#error "E_ABI_PLATFORM: this provider includes the Sega CD header but the target platform is different"
#endif

typedef enum SegaCdSpace {
  SEGA_SCD_SPACE_MAIN_WORK_RAM = 1, /* 64 KiB; the only mod-writable space */
  SEGA_SCD_SPACE_MAIN_WORD_RAM,     /* read only, and only while the main CPU owns it. 2M mode: offsets 0..0x3FFFF. 1M mode: offsets 0..0x1FFFF of the bank main sees (a larger offset is not owned) */
  SEGA_SCD_SPACE_SUB_PRG_RAM,       /* 512 KiB, read only, and only through main's window: main holds the sub bus and the offset lies in the 128 KiB bank the window shows */
  SEGA_SCD_SPACE_GATE_COMM,         /* 34 bytes, read only: offset 0 main flag ($A1200E), 1 sub flag ($A1200F), 2..17 the command words ($A12010), 18..33 the status words ($A12020) */
  /* ABI minor 8 (ADR 0405): 256 KiB, read only, `render` only, capability frame.sub_ram: Word RAM in 2M mode at the offsets the sub processor sees from $80000, whichever processor holds it
   * (in 1M mode the space is unavailable: SEGA_MOD_E_NOT_OWNER without a fault). With frame.sub_ram, `render` also reads the declared sub.prg_ram ranges. Both come from a copy taken at frame-end;
   * a provider cannot write them, and reading them synchronises and perturbs nothing. At most SEGA_SCD_FRAME_SUB_RAM_MAX bytes in all. */
  SEGA_SCD_SPACE_SUB_WORD_RAM
} SegaCdSpace;

#define SEGA_SCD_FRAME_SUB_RAM_MAX 393216U

#define SEGA_SCD_GATE_COMM_BYTES 34U

#define SEGA_SCD_BUTTON_UP 0x01U
#define SEGA_SCD_BUTTON_DOWN 0x02U
#define SEGA_SCD_BUTTON_LEFT 0x04U
#define SEGA_SCD_BUTTON_RIGHT 0x08U
#define SEGA_SCD_BUTTON_B 0x10U
#define SEGA_SCD_BUTTON_C 0x20U
#define SEGA_SCD_BUTTON_A 0x40U
#define SEGA_SCD_BUTTON_START 0x80U

typedef struct SegaCdFeatures {
  uint32_t size; /* the host's sizeof */
  uint32_t work_ram_bytes, word_ram_bytes, vram_bytes, cram_bytes, vsram_bytes; /* 65536, 262144, 65536, 128, 80 */
  uint8_t disc_identity[32];                                                    /* segarecomp.disc.v1 digest, read only */
  uint32_t reserved[8];
  /* Appended by SEG-145-T013 (ABI minor 6; declare abi.minor = 6 and required_minor = 6, and read it only when `size` covers it). Non-NULL exactly when audio.command.send or audio.event.read was granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 6)
  const void *e_abi_minor_6_required_audio;
#else
  const SegaModAudioApi *audio;
#endif
  /* Appended by SEG-148-T015 (ABI minor 7; declare abi.minor = 7 and required_minor = 7, and read them only when `size` covers them). The Genesis VDP's render output and exact-frame view, with the
   * semantics documented in segarecomp_mod_genesis_vdp.h:
   *   render  non-NULL exactly when overlay.rgba or scenery.words was granted (each output call still checks its own grant). Calls are legal only inside `render`.
   *   frame   non-NULL only inside the exact-frame `render` callback of a provider that REQUIRES frame.vdp: it runs once per presented frame at the presentation seam of the vertical-blank onset
   *           that completes the frame (never also at the ordinary render time). `work_ram` is the main work RAM copied after this onset's frame-end (NULL unless frame.work_ram was granted), `vram`
   *           and `lines` are copies of the completed frame's VRAM and per-line registers, CRAM and VSRAM. A presented frame is journaled (ADR 0358: every active-display VRAM write at the
   *           line of its effect on the Sega CD timeline): then `flags` carries SEGA_GEN_FRAME_VRAM_FRAME_START and `vram` is the VRAM when line 0 began; a frame without a journal (an
   *           overflow, the first frame after a restore) has `flags` 0 and the onset's VRAM. Nothing of Word RAM, PRG RAM or the sub processor is in the view (Word RAM: frame.word_ram and `host->read`).
   *   vdp     non-NULL exactly when frame.vdp was granted.
   * An ordinary (not exact-frame) provider's render callback runs at the onset's render phase; its output belongs to the frame presented at that same onset. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 7)
  const void *e_abi_minor_7_required_render;
  const void *e_abi_minor_7_required_frame;
  const void *e_abi_minor_7_required_vdp;
#else
  const SegaGenesisRenderApi *render;
  const SegaGenesisFrameView *frame;
  const SegaGenesisVdpHelpers *vdp;
#endif
  /* Appended by ADR 0406 (ABI minor 8; declare abi.minor = 8 and required_minor = 8, and read it only when `size` covers it). output.rumble: requests a rumble of the gamepad of `port` (1 or 2): `low` / `high`
   * are the motor strengths (0..65535), `duration_ms` 0..2000 (0 stops). Committed with the callback (the latest request per port wins); presentation-only output, not guest state, not saved. NULL unless granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 8)
  const void *e_abi_minor_8_required_rumble;
#else
  int (*rumble)(uint32_t port, uint32_t low, uint32_t high, uint32_t duration_ms);
#endif
} SegaCdFeatures;

#endif /* SEGARECOMP_MOD_SCD_H */
