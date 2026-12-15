/* SEG-154-T003/T004 (ADR 0365): the sub kernel's CD layer state (in the kernel's variable area, therefore in every snapshot). */
#ifndef FW_CD_H
#define FW_CD_H

#include <stdint.h>

#define FW_CD_QUEUE 4U            /* queued DRIVE / CD-ROM requests (bounded; overflow is a typed fault, never a silent drop) */
#define FW_CD_RING 6U             /* decoded blocks held for the caller (the CDC's 16 KiB buffer holds six 2,352-byte blocks) */
#define FW_CD_MAX_TRACKS 99U
#define FW_CD_TRANSFER 2048U      /* bytes CDCREAD prepares and CDCTRN moves: the Mode-1 user data (the documented $920 advance is unresolved: inventory) */
#define FW_CD_TRANSFER_ADVANCE 2048U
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
} FwCd;

extern FwCd fw_cd;

void fw_cd_init(void);
void fw_cd_level4(void);
void fw_cd_level5(void);
uint16_t fw_cdbios(FwRegs *r);

#endif
