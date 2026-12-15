/* SEG-154-T003/T004 (ADR 0365): the sub kernel's CD layer state (in the kernel's variable area, therefore in every snapshot). */
#ifndef FW_CD_H
#define FW_CD_H

#include <stdint.h>

#define FW_CD_QUEUE 4U            /* queued DRIVE / CD-ROM requests (bounded; overflow is a typed fault, never a silent drop) */
#define FW_CD_RING 6U             /* decoded blocks held for the caller (the CDC's 16 KiB buffer holds six 2,352-byte blocks) */
#define FW_CD_MAX_TRACKS 99U
#define FW_CD_TRANSFER 2336U      /* bytes CDCREAD prepares and CDCTRN moves after the 4-byte header ($920, inventory: agreed) */
#define FW_CD_TRANSFER_ADVANCE 2336U
#define FW_CD_HOLD_AT 3U          /* blocks held before the drive pauses: with the 2-block pre-seek and the block in flight, at most 6 blocks are
                                     written to the CDC's 16 KiB buffer between two drains, so no undelivered block is ever overwritten */
#define FW_CD_DRVINIT_SETTLE 150U /* drive ticks (2 s) DRVINIT stays busy after its TOC read (documented pause) */
#define FW_CD_INTERNAL_TOC 0xFFFFU

typedef struct {
  uint32_t d0, d1, a0, a1;
} FwRegs;

typedef struct {
  uint16_t fn;
  uint16_t pad;
  uint32_t a, b;
} FwCdRequest;

typedef struct {
  FwCdRequest queue[FW_CD_QUEUE];
  uint8_t queue_head, queue_count, busy, sent;
  uint16_t last_fn;
  uint16_t pad0;
  uint32_t ticks;
  uint8_t rs0, rs1, pad3[2];
  uint32_t abs_msf;
  /* TOC */
  uint8_t toc_phase, toc_valid, toc_track, first_track, last_track, pad1[3];
  uint32_t leadout;
  uint32_t track_start[FW_CD_MAX_TRACKS + 1U];
  uint8_t track_data[FW_CD_MAX_TRACKS + 1U];
  /* data read */
  uint8_t rom_active, rom_any, rom_held, reading;
  uint32_t rom_next, rom_end;
  uint8_t ring_head, ring_count, pad2[2];
  uint16_t ring_pt[FW_CD_RING];
  uint32_t ring_header[FW_CD_RING];
  uint32_t last_header;
  /* audio level */
  uint16_t volume, master_volume;
  uint16_t cdc_mode, pad4;
  uint8_t toc_end, autoplay, autoplay_track, pad5;
  uint16_t settle;
} FwCd;

extern FwCd fw_cd;

void fw_cd_init(void);
void fw_cd_level4(void);
void fw_cd_level5(void);
uint16_t fw_cdbios(FwRegs *r);

#endif
